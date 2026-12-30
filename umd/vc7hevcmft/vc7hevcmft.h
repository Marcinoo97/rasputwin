/*
 * RasPutWin - VideoCore VII Hardware HEVC Media Foundation Transform
 *
 * Clean-room Room B Asynchronous D3D11-Aware Hardware Decoder MFT for
 * Raspberry Pi 5 (BCM2712 / BRCM2716 Node 1 + V3D 7.1 Node 0 + HVS6 MPO3).
 *
 * Copyright (c) 2026, RasPutWin Project.
 * SPDX-License-Identifier: MIT
 */

#pragma once

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <unknwn.h>
#include <d3d11_1.h>
#include <dxgi1_2.h>
#include <dxva.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfobjects.h>
#include <mftransform.h>
#include <mferror.h>
#include <evr.h>

/* {7C563736-4845-5643-4D46-543030303031} */
static const GUID CLSID_Vc7HevcMft = {
    0x7c563736u, 0x4845u, 0x5643u,
    { 0x4du, 0x46u, 0x54u, 0x30u, 0x30u, 0x30u, 0x30u, 0x31u }
};

#define VC7_HEVC_MFT_FRIENDLY_NAME  L"RasPutWin VideoCore VII HEVC Hardware Decoder MFT"
#define VC7_HEVC_MFT_HW_URL         L"RasPutWinVC7HevcDecoder"
#define VC7_HEVC_MFT_VENDOR_ID      L"VEN_14E4"

extern volatile LONG g_Vc7HevcMftModuleRefs;

static inline void Vc7MftModuleAddRef(void)
{
    InterlockedIncrement(&g_Vc7HevcMftModuleRefs);
}

static inline void Vc7MftModuleRelease(void)
{
    InterlockedDecrement(&g_Vc7HevcMftModuleRefs);
}

HRESULT Vc7HevcMftCreateInstance(REFIID riid, void **ppvObject);

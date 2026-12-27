/** @file
 *
 *  TPM 2.0 Device Library over ARM TrustZone SMC CRB (StartMethod = 11)
 *  Drives BL31 fTPM 2.0 at 0x00210000 via SMC 0x82000001 and runs
 *  TPM2_Startup(SU_CLEAR) + TPM2_SelfTest on PrePi boot before Tcg2Dxe.
 *
 *  Copyright (c) 2026, RasPutWin Contributors
 *
 *  SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 **/

#include <Uefi.h>
#include <IndustryStandard/Tpm20.h>
#include <Library/ArmLib.h>
#include <Library/ArmSmcLib.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/IoLib.h>
#include <Library/Tpm2DeviceLib.h>

#define RPI5_TPM2_CRB_BASE          0x00210000ULL
#define CRB_LOC_CTRL_OFF            0x08U
#define CRB_LOC_STS_OFF             0x0CU
#define CRB_CTRL_REQ_OFF            0x40U
#define CRB_CTRL_STS_OFF            0x44U
#define CRB_CTRL_START_OFF          0x4CU
#define CRB_DATA_BUF_OFF            0x80U
#define CRB_DATA_BUF_MAX            0xF80U

#define RPI5_SMC32_TPM2_START       0x82000001U

STATIC BOOLEAN mRpi5FtpmInitialized = FALSE;

STATIC
EFI_STATUS
Rpi5SmcCrbInvoke (
  VOID
  )
{
  ARM_SMC_ARGS  SmcArgs;

  ZeroMem (&SmcArgs, sizeof (SmcArgs));
  SmcArgs.Arg0 = RPI5_SMC32_TPM2_START;
  ArmDataSynchronizationBarrier ();
  ArmCallSmc (&SmcArgs);
  ArmDataSynchronizationBarrier ();

  return (SmcArgs.Arg0 == 0) ? EFI_SUCCESS : EFI_DEVICE_ERROR;
}

EFI_STATUS
EFIAPI
Tpm2SubmitCommand (
  IN UINT32      InputParameterBlockSize,
  IN UINT8       *InputParameterBlock,
  IN OUT UINT32  *OutputParameterBlockSize,
  IN UINT8       *OutputParameterBlock
  )
{
  EFI_STATUS  Status;
  UINT8       *DataBuf;
  UINT32      RespSize;

  if ((InputParameterBlock == NULL) ||
      (OutputParameterBlockSize == NULL) ||
      (OutputParameterBlock == NULL) ||
      (InputParameterBlockSize < sizeof (TPM2_COMMAND_HEADER)) ||
      (InputParameterBlockSize > CRB_DATA_BUF_MAX))
  {
    return EFI_INVALID_PARAMETER;
  }

  DataBuf = (UINT8 *)(UINTN)(RPI5_TPM2_CRB_BASE + CRB_DATA_BUF_OFF);

  // Ready CRB & copy command
  MmioWrite32 (RPI5_TPM2_CRB_BASE + CRB_CTRL_REQ_OFF, 0x1U);
  CopyMem (DataBuf, InputParameterBlock, InputParameterBlockSize);
  MmioWrite32 (RPI5_TPM2_CRB_BASE + CRB_CTRL_START_OFF, 0x1U);

  Status = Rpi5SmcCrbInvoke ();
  if (EFI_ERROR (Status)) {
    return Status;
  }

  if ((MmioRead32 (RPI5_TPM2_CRB_BASE + CRB_CTRL_START_OFF) & 0x1U) != 0U) {
    return EFI_TIMEOUT;
  }

  if ((MmioRead32 (RPI5_TPM2_CRB_BASE + CRB_CTRL_STS_OFF) & 0x1U) != 0U) {
    return EFI_DEVICE_ERROR;
  }

  RespSize = SwapBytes32 (ReadUnaligned32 ((CONST UINT32 *)(DataBuf + 2)));
  if ((RespSize < sizeof (TPM2_RESPONSE_HEADER)) || (RespSize > CRB_DATA_BUF_MAX)) {
    return EFI_DEVICE_ERROR;
  }

  if (*OutputParameterBlockSize < RespSize) {
    *OutputParameterBlockSize = RespSize;
    return EFI_BUFFER_TOO_SMALL;
  }

  CopyMem (OutputParameterBlock, DataBuf, RespSize);
  *OutputParameterBlockSize = RespSize;

  return EFI_SUCCESS;
}

EFI_STATUS
EFIAPI
Tpm2RequestUseTpm (
  VOID
  )
{
  EFI_STATUS  Status;
  UINT8       Resp[64];
  UINT32      RespLen;

  // Request Locality 0 if not yet granted
  if ((MmioRead32 (RPI5_TPM2_CRB_BASE + CRB_LOC_STS_OFF) & 0x1U) == 0U) {
    MmioWrite32 (RPI5_TPM2_CRB_BASE + CRB_LOC_CTRL_OFF, 0x1U);
    Status = Rpi5SmcCrbInvoke ();
    if (EFI_ERROR (Status)) {
      return Status;
    }
  }

  if ((MmioRead32 (RPI5_TPM2_CRB_BASE + CRB_LOC_STS_OFF) & 0x1U) == 0U) {
    return EFI_NOT_FOUND;
  }

  // On PEI-less PrePi boot, issue TPM2_Startup(TPM_SU_CLEAR) + TPM2_SelfTest once
  if (!mRpi5FtpmInitialized) {
    STATIC CONST UINT8 StartupCmd[12] = {
      0x80, 0x01, 0x00, 0x00, 0x00, 0x0C, 0x00, 0x00, 0x01, 0x44, 0x00, 0x00
    };
    STATIC CONST UINT8 SelfTestCmd[11] = {
      0x80, 0x01, 0x00, 0x00, 0x00, 0x0B, 0x00, 0x00, 0x01, 0x43, 0x00
    };

    mRpi5FtpmInitialized = TRUE;

    RespLen = sizeof (Resp);
    Status  = Tpm2SubmitCommand (sizeof (StartupCmd), (UINT8 *)StartupCmd, &RespLen, Resp);
    if (EFI_ERROR (Status)) {
      DEBUG ((DEBUG_ERROR, "RasPutWin fTPM: TPM2_Startup transport error: %r\n", Status));
      return Status;
    }

    RespLen = sizeof (Resp);
    (VOID)Tpm2SubmitCommand (sizeof (SelfTestCmd), (UINT8 *)SelfTestCmd, &RespLen, Resp);
  }

  return EFI_SUCCESS;
}

EFI_STATUS
EFIAPI
Tpm2RegisterTpm2DeviceLib (
  IN TPM2_DEVICE_INTERFACE  *Tpm2Device
  )
{
  return EFI_UNSUPPORTED;
}

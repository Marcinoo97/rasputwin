/** @file
 *
 *  Copyright (c) 2023, Mario Bălănică <mariobalanica02@gmail.com>
 *
 *  SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 **/

#ifndef __BOARD_INFO_LIB_H__
#define __BOARD_INFO_LIB_H__

EFI_STATUS
EFIAPI
BoardInfoGetRevisionCode (
  OUT   UINT32  *RevisionCode
  );

EFI_STATUS
EFIAPI
BoardInfoGetSerialNumber (
  OUT   UINT64  *SerialNumber
  );

EFI_STATUS
EFIAPI
BoardInfoGetMacAddress (
  IN    CONST CHAR8  *AliasName,
  OUT   UINT64       *PackedMac48
  );

#endif /* __BOARD_INFO_LIB_H__ */

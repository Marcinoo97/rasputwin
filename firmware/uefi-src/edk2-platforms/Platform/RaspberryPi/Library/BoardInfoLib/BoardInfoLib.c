/** @file
 *
 *  Copyright (c) 2023, Mario Bălănică <mariobalanica02@gmail.com>
 *
 *  SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 **/

#include <Uefi.h>
#include <Library/BoardInfoLib.h>
#include <Library/FdtPlatformLib.h>
#include <libfdt.h>

EFI_STATUS
EFIAPI
BoardInfoGetRevisionCode (
  OUT   UINT32  *RevisionCode
  )
{
  VOID            *Fdt;
  INT32           Node;
  CONST VOID      *Property;
  INT32           Length;

  Fdt = FdtPlatformGetBase ();
  if (Fdt == NULL) {
    return EFI_NOT_FOUND;
  }

  Node = fdt_path_offset (Fdt, "/system");
  if (Node < 0) {
    return EFI_NOT_FOUND;
  }

  Property = fdt_getprop (Fdt, Node, "linux,revision", &Length);
  if (Property == NULL) {
    return EFI_NOT_FOUND;
  } else if (Length != sizeof (UINT32)) {
    return EFI_BAD_BUFFER_SIZE;
  }

  *RevisionCode = fdt32_to_cpu (*(UINT32 *) Property);

  return EFI_SUCCESS;
}

EFI_STATUS
EFIAPI
BoardInfoGetSerialNumber (
  OUT   UINT64  *SerialNumber
  )
{
  VOID            *Fdt;
  INT32           Node;
  CONST VOID      *Property;
  INT32           Length;

  Fdt = FdtPlatformGetBase ();
  if (Fdt == NULL) {
    return EFI_NOT_FOUND;
  }

  Node = fdt_path_offset (Fdt, "/system");
  if (Node < 0) {
    return EFI_NOT_FOUND;
  }

  Property = fdt_getprop (Fdt, Node, "linux,serial", &Length);
  if (Property == NULL) {
    return EFI_NOT_FOUND;
  } else if (Length != sizeof (UINT64)) {
    return EFI_BAD_BUFFER_SIZE;
  }

  *SerialNumber = fdt64_to_cpu (*(UINT64 *) Property);

  return EFI_SUCCESS;
}

EFI_STATUS
EFIAPI
BoardInfoGetMacAddress (
  IN    CONST CHAR8  *AliasName,
  OUT   UINT64       *PackedMac48
  )
{
  VOID            *Fdt;
  CONST CHAR8     *NodePath;
  INT32           Node;
  CONST UINT8     *Bytes;
  INT32           Length;

  if ((AliasName == NULL) || (PackedMac48 == NULL)) {
    return EFI_INVALID_PARAMETER;
  }

  Fdt = FdtPlatformGetBase ();
  if (Fdt == NULL) {
    return EFI_NOT_FOUND;
  }

  NodePath = fdt_get_alias (Fdt, AliasName);
  if (NodePath == NULL) {
    return EFI_NOT_FOUND;
  }

  Node = fdt_path_offset (Fdt, NodePath);
  if (Node < 0) {
    return EFI_NOT_FOUND;
  }

  Bytes = (CONST UINT8 *)fdt_getprop (Fdt, Node, "local-mac-address", &Length);
  if (Bytes == NULL) {
    Bytes = (CONST UINT8 *)fdt_getprop (Fdt, Node, "local-bd-address", &Length);
  }
  if (Bytes == NULL) {
    return EFI_NOT_FOUND;
  }
  if (Length != 6) {
    return EFI_BAD_BUFFER_SIZE;
  }

  *PackedMac48 = ((UINT64)Bytes[0]) |
                 ((UINT64)Bytes[1] << 8) |
                 ((UINT64)Bytes[2] << 16) |
                 ((UINT64)Bytes[3] << 24) |
                 ((UINT64)Bytes[4] << 32) |
                 ((UINT64)Bytes[5] << 40);

  return EFI_SUCCESS;
}

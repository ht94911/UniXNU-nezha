// SPDX-License-Identifier: BSD-2-Clause-Patent
#ifndef NEZHA_BOOT_OPTION_H
#define NEZHA_BOOT_OPTION_H
#include <Uefi.h>
BOOLEAN NezhaParseUniXnuOption (CONST UINT8 *Data, UINTN Size, CONST EFI_GUID *App,
                             UINTN *PathOffset, UINTN *PathSize);
EFI_STATUS NezhaBootUniXnu (EFI_HANDLE Parent);
#endif

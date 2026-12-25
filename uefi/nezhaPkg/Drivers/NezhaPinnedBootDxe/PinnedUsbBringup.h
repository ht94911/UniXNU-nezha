// SPDX-License-Identifier: BSD-2-Clause-Patent
// SM8850 (nezha / Kaanapali) Cold USB 2.0 Device-Mode Bringup for PC-less boot_b.
//
// Sources:
//   - N0 live DT (evidence/n0-20261026/live-props.txt): ssusb@a600000, hsphy@88e3000,
//     eusb2-repeater@fd00 on SPMI Bus 1 (PMIH010X SID 7), RPMh rails L4F/L1D/L3D/L15B/L5B_E0.
//   - Linux drivers/clk/qcom/gcc-kaanapali.c & tcsrcc-kaanapali.c
//   - Linux drivers/phy/qualcomm/phy-qcom-m31-eusb2.c & phy-qcom-eusb2-repeater.c
//   - Linux drivers/usb/dwc3/dwc3-qcom.c (HS-only UTMI clock select)
//   - Proven SM8850 RPMh TCS voter (NezhaInput.c) & SPMI v8 Bus 1 driver (Sm8850SpmiV8.c)
//   - Reference cold DWC3 core sequence (nabu-usb-cdc QcomUsbPrepare.c)
//
// If ABL already initialized USB (fastboot boot), this is a 100% read-only no-op.
// On cold boot_b, it brings USB30/M31-eUSB2/Repeater/DWC3 into the exact halted
// DEVICE-mode state that XNU QcomXnuUsbDebug inherits via QcomUsbInspectInherited().

#ifndef NEZHA_PINNED_USB_BRINGUP_H
#define NEZHA_PINNED_USB_BRINGUP_H

#include <Uefi.h>
#include <Protocol/Cpu.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/IoLib.h>
#include <Library/PrintLib.h>
#include <Library/TimerLib.h>
#include <Library/UefiBootServicesTableLib.h>

STATIC CONST EFI_GUID mUsbCpuArchGuid = EFI_CPU_ARCH_PROTOCOL_GUID;

STATIC VOID NusbConLine (CONST CHAR8 *Ascii) {
  DEBUG ((DEBUG_ERROR, "%a\n", Ascii));
}

// Physical bases (SM8850 N0 live DT)
#define NUSB_GCC_PA         0x00100000ULL
#define NUSB_TCSR_DYN_PA    0x01fc6000ULL
#define NUSB_TCSRCC_PA      0x01fd5000ULL
#define NUSB_M31_PHY_PA     0x088e3000ULL
#define NUSB_QMP_PHY_PA     0x088e8000ULL
#define NUSB_DWC3_PA        0x0a600000ULL
#define NUSB_SPMI_CORE_PA   0x0c400000ULL
#define NUSB_SPMI_MAP_PA    0x0c403000ULL
#define NUSB_SPMI_OWN0_PA   0x0c42a000ULL
#define NUSB_SPMI_OWN1_PA   0x0c43b000ULL
#define NUSB_SPMI_OBS_PA    0x0c4c0000ULL
#define NUSB_SPMI_WR_PA     0x0c900000ULL
#define NUSB_RSC_DRV2_PA    0x18920000ULL
#define NUSB_CMDDB_PA       0x81c60000ULL

// GCC USB30 Prim, QUSB2PHY, and USB3 QMP PHY offsets (gcc-kaanapali.c & qcom,kaanapali-gcc.h)
#define NUSB_GCC_QUSB2_BCR  0x12000U
#define NUSB_GCC_U3PHY_BCR  0x50000U
#define NUSB_GCC_U3DP_BCR   0x50008U
#define NUSB_GCC_U3_GDSCR   0x50018U
#define NUSB_GCC_U3_CFGGDSC 0x5001cU
#define NUSB_GCC_BCR        0x39000U
#define NUSB_GCC_GDSCR      0x39004U
#define NUSB_GCC_CFG_GDSCR  0x39008U
#define NUSB_GCC_MASTER     0x39018U
#define NUSB_GCC_SLEEP      0x39028U
#define NUSB_GCC_MOCK_UTMI  0x3902cU
#define NUSB_GCC_MST_CMD    0x39034U
#define NUSB_GCC_MST_CFG    0x39038U
#define NUSB_GCC_UTMI_CMD   0x3904cU
#define NUSB_GCC_UTMI_CFG   0x39050U
#define NUSB_GCC_PHY_AUX    0x39068U
#define NUSB_GCC_COM_AUX    0x3906cU
#define NUSB_GCC_PIPE_CBCR  0x39070U
#define NUSB_GCC_PIPE_MUX   0x39074U
#define NUSB_GCC_AUX_CMD    0x39078U
#define NUSB_GCC_AUX_CFG    0x3907cU
#define NUSB_GCC_CFG_NOC    0x39090U
#define NUSB_GCC_AGGRE_AXI  0x39094U

// TCSR USB3 & USB2 refclks (tcsrcc-kaanapali.c: 0x1504c & 0x1505c inside 0x01fc0000)
#define NUSB_TCSR_USB3_REF  0x01fd504cULL
#define NUSB_TCSR_USB2_REF  0x01fd505cULL

// QSCRATCH (inside 0x0a600000 + 0xf8800)
#define NUSB_QSCR_GENCFG    0x0f8808U
#define NUSB_QSCR_HSPHY     0x0f8810U
#define NUSB_QSCR_PWR_EVNT  0x0f885cU

// M31 eUSB2 PHY FSEL (default 6 = 38.4 MHz; overridable via -DNUSB_PHY_FSEL=4 for 19.2 MHz)
#ifndef NUSB_PHY_FSEL
#define NUSB_PHY_FSEL 6U
#endif

// DWC3 core registers
#define NUSB_DWC3_GCTL      0x0c110U
#define NUSB_DWC3_GSTS      0x0c118U
#define NUSB_DWC3_GSNPSID   0x0c120U
#define NUSB_DWC3_GUSB2CFG  0x0c200U
#define NUSB_DWC3_GUSB3PIPE 0x0c2c0U
#define NUSB_DWC3_DCFG      0x0c700U
#define NUSB_DWC3_DCTL      0x0c704U
#define NUSB_DWC3_DSTS      0x0c70cU

STATIC UINT32 NusbRd32 (UINT64 Addr) {
  UINT32 V = MmioRead32 ((UINTN)Addr);
  MemoryFence ();
  return V;
}

STATIC VOID NusbWr32 (UINT64 Addr, UINT32 Val) {
  MemoryFence ();
  MmioWrite32 ((UINTN)Addr, Val);
  MemoryFence ();
}

STATIC VOID NusbMask32 (UINT64 Addr, UINT32 Mask, UINT32 Set) {
  UINT32 V = NusbRd32 (Addr);
  NusbWr32 (Addr, (V & ~Mask) | (Set & Mask));
}

STATIC EFI_STATUS NusbMapMmio (EFI_CPU_ARCH_PROTOCOL *Cpu, UINT64 Base, UINT64 Size, UINT64 Attr) {
  EFI_STATUS St = Cpu->SetMemoryAttributes (Cpu, Base, Size, Attr);
  if (EFI_ERROR (St)) {
    DEBUG ((DEBUG_ERROR, "NUSB: SetMemoryAttributes(0x%Lx, 0x%Lx) = %r\n", Base, Size, St));
  }
  return St;
}

// ---- RPMh cmd-db + RSC DRV2 active TCS regulator voter (proven in NezhaInput.c) ----
STATIC UINT16 NusbCmdDb16 (UINT32 Off) {
  UINT32 W = NusbRd32 (NUSB_CMDDB_PA + (Off & ~3U));
  return (UINT16)(W >> (8U * (Off & 3U)));
}

STATIC BOOLEAN NusbCmdDbLookup (CONST CHAR8 *Name, UINT32 *OutAddr) {
  UINT32 Key[2] = {0, 0};
  UINT32 I, J, Matches = 0;
  if (NusbRd32 (NUSB_CMDDB_PA + 4) != 0x0c0330dbU) return FALSE;
  for (I = 0; I < 8 && Name[I]; ++I) {
    Key[I / 4] |= ((UINT32)(UINT8)Name[I]) << (8U * (I % 4));
  }
  for (I = 0; I < 8; ++I) {
    UINT32 H = 8U + 16U * I;
    UINT16 Slave = NusbCmdDb16 (H);
    UINT32 Entries = 144U + (UINT32)NusbCmdDb16 (H + 2);
    UINT16 Count = NusbCmdDb16 (H + 6);
    if (!Slave) break;
    if ((Entries & 3U) || Entries + (UINT32)Count * 24U > 0x20000U) return FALSE;
    for (J = 0; J < Count; ++J) {
      UINT32 E = Entries + 24U * J;
      if (NusbRd32 (NUSB_CMDDB_PA + E) == Key[0] && NusbRd32 (NUSB_CMDDB_PA + E + 4) == Key[1]) {
        UINT32 Addr = NusbRd32 (NUSB_CMDDB_PA + E + 16);
        if (Slave == 4 && ((Addr >> 16) & 7U) == 4 && !(Addr & 15U)) {
          *OutAddr = Addr;
          ++Matches;
        }
      }
    }
  }
  return Matches == 1;
}

STATIC BOOLEAN NusbRscSync (UINT32 Off, UINT32 Val) {
  UINT32 I;
  NusbWr32 (NUSB_RSC_DRV2_PA + Off, Val);
  for (I = 0; I < 1000; ++I) {
    if (NusbRd32 (NUSB_RSC_DRV2_PA + Off) == Val) return TRUE;
    MicroSecondDelay (1);
  }
  return FALSE;
}

STATIC BOOLEAN NusbVoteRail (CONST CHAR8 *Name, UINT32 Mv) {
  UINT32 Addr = 0, Id, Cfg, Major, Ntcs, Ncpt, Tcs = 0xd00U, T;
  UINT32 OffWait, OffCtrl, OffSt, OffEn, OffMsg, OffAddr, OffData, OffCst, Stride;
  INT32 Chosen = -1;
  UINT32 B, Bit, IrqEn, C, Us;
  UINT32 Offs[3] = {0, 8, 4};
  UINT32 Vals[3];
  Vals[0] = Mv; Vals[1] = 7U; Vals[2] = 1U;

  if (!NusbCmdDbLookup (Name, &Addr)) {
    DEBUG ((DEBUG_ERROR, "NUSB: cmd-db miss %a\n", Name));
    return FALSE;
  }
  Id = NusbRd32 (NUSB_RSC_DRV2_PA + 0);
  Cfg = NusbRd32 (NUSB_RSC_DRV2_PA + 0x0c);
  Major = (Id >> 16) & 0xffU;
  Ntcs = (Cfg >> 12) & 0x3fU;
  Ncpt = (Cfg >> 27) & 0x1fU;
  if (Major >= 3) {
    OffWait = 0x20; OffCtrl = 0x24; OffSt = 0x28; OffEn = 0x2c;
    OffMsg = 0x34; OffAddr = 0x38; OffData = 0x3c; OffCst = 0x40; Stride = 24;
  } else if (Major == 2) {
    OffWait = 0x10; OffCtrl = 0x14; OffSt = 0x18; OffEn = 0x1c;
    OffMsg = 0x30; OffAddr = 0x34; OffData = 0x38; OffCst = 0x3c; Stride = 20;
  } else {
    return FALSE;
  }
  if (Ntcs < 3 || Ntcs > 16 || Ncpt < 3 || Ncpt > 16) return FALSE;
  for (T = 0; T < 3; ++T) {
    UINT32 Tb = Tcs + T * 0x2a0U;
    UINT32 St = NusbRd32 (NUSB_RSC_DRV2_PA + Tb + OffSt);
    UINT32 Ct = NusbRd32 (NUSB_RSC_DRV2_PA + Tb + OffCtrl);
    UINT32 En = NusbRd32 (NUSB_RSC_DRV2_PA + Tb + OffEn);
    UINT32 Wt = NusbRd32 (NUSB_RSC_DRV2_PA + Tb + OffWait);
    if (St != 0 && St != 0xffffffffU && Ct == 0 && En == 0 && Wt == 0 &&
        !(NusbRd32 (NUSB_RSC_DRV2_PA + Tcs + 4) & (1U << T))) {
      Chosen = (INT32)T;
      break;
    }
  }
  if (Chosen < 0) return FALSE;
  B = Tcs + (UINT32)Chosen * 0x2a0U;
  Bit = 1U << (UINT32)Chosen;
  IrqEn = NusbRd32 (NUSB_RSC_DRV2_PA + Tcs);
  if (!NusbRscSync (Tcs, IrqEn & ~Bit)) return FALSE;
  for (C = 0; C < 3; ++C) {
    UINT32 Cmd = B + C * Stride;
    if (!NusbRscSync (Cmd + OffMsg, 8U | (1U << 8) | (1U << 16)) ||
        !NusbRscSync (Cmd + OffAddr, Addr + Offs[C]) ||
        !NusbRscSync (Cmd + OffData, Vals[C])) {
      (VOID)NusbRscSync (Tcs, IrqEn);
      return FALSE;
    }
  }
  if (!NusbRscSync (B + OffWait, 7U) || !NusbRscSync (B + OffEn, 7U) ||
      !NusbRscSync (B + OffCtrl, 0U) || !NusbRscSync (B + OffCtrl, 1U << 16)) {
    (VOID)NusbRscSync (Tcs, IrqEn);
    return FALSE;
  }
  NusbWr32 (NUSB_RSC_DRV2_PA + B + OffCtrl, (1U << 16) | (1U << 24));
  for (Us = 0; Us < 50000; ++Us) {
    BOOLEAN All = TRUE;
    for (C = 0; C < 3; ++C) {
      UINT32 Cs = NusbRd32 (NUSB_RSC_DRV2_PA + B + OffCst + C * Stride);
      if (Cs == 0xffffffffU || (Cs & 0x10100U) != 0x10100U) All = FALSE;
    }
    if (All && NusbRd32 (NUSB_RSC_DRV2_PA + B + OffSt) != 0) break;
    MicroSecondDelay (1);
  }
  (VOID)NusbRscSync (B + OffCtrl, 1U << 16);
  (VOID)NusbRscSync (B + OffCtrl, 0U);
  (VOID)NusbRscSync (B + OffEn, 0U);
  (VOID)NusbRscSync (B + OffWait, 0U);
  NusbWr32 (NUSB_RSC_DRV2_PA + Tcs + 8, Bit);
  (VOID)NusbRscSync (Tcs, IrqEn);
  return TRUE;
}

// ---- SPMI v8 Bus 1 helper for PMIH010X SID 7 eUSB2 repeater @ 0xfd00 (PPID 0x7fd) ----
STATIC BOOLEAN NusbSpmiWait (UINT64 Base, UINT32 *OutSt) {
  UINT32 I;
  for (I = 0; I < 2000; ++I) {
    UINT32 S = NusbRd32 (Base + 8);
    if (S & 1U) {
      if (OutSt) *OutSt = S;
      return (S & 0xeU) == 0;
    }
    MicroSecondDelay (1);
  }
  return FALSE;
}

STATIC BOOLEAN NusbSpmiBus1Find (UINT16 Ppid, UINT16 *OutApid, UINT8 *OutOwn) {
  UINT32 Ver = NusbRd32 (NUSB_SPMI_CORE_PA);
  UINT32 N0 = NusbRd32 (NUSB_SPMI_CORE_PA + 4) & 0x1fffU;
  UINT32 N1 = NusbRd32 (NUSB_SPMI_CORE_PA + 8) & 0x1fffU;
  UINT32 Local;
  BOOLEAN Found = FALSE;
  if (Ver < 0x80000000U || Ver >= 0x90000000U || !N0 || !N1 || N0 + N1 > 8192U) return FALSE;
  for (Local = 0; Local < N1; ++Local) {
    UINT32 Apid = N0 + Local;
    UINT32 Map = NusbRd32 (NUSB_SPMI_MAP_PA + 4ULL * Apid);
    if (!Map || (Map & 0x1fffU) != Ppid) continue;
    UINT32 Own0 = NusbRd32 (NUSB_SPMI_OWN0_PA + 4ULL * Apid) & 7U;
    UINT32 Own1 = NusbRd32 (NUSB_SPMI_OWN1_PA + 4ULL * Local) & 7U;
    UINT32 Own = (Own0 == 0 && Own1 == 0) ? 0U : (Own1 ? Own1 : Own0);
    if (!Found || Own == 0) {
      *OutApid = (UINT16)Apid;
      if (OutOwn) *OutOwn = (UINT8)Own;
      Found = TRUE;
    }
  }
  return Found;
}

STATIC BOOLEAN NusbSpmiWrite8 (UINT16 Apid, UINT8 Reg, UINT8 Val) {
  UINT64 Base = NUSB_SPMI_WR_PA + (UINT64)Apid * 0x200ULL;
  NusbWr32 (Base + 0x10, Val);
  NusbWr32 (Base + 0x00, ((UINT32)Reg << 4));
  return NusbSpmiWait (Base, NULL);
}

STATIC BOOLEAN NusbSpmiRead8 (UINT16 Apid, UINT8 Reg, UINT8 *OutVal) {
  UINT64 Base = NUSB_SPMI_OBS_PA + (UINT64)Apid * 0x20ULL;
  NusbWr32 (Base + 0x00, (1U << 27) | ((UINT32)Reg << 4));
  if (!NusbSpmiWait (Base, NULL)) return FALSE;
  *OutVal = (UINT8)(NusbRd32 (Base + 0x18) & 0xffU);
  return TRUE;
}

// ---- GCC helpers ----
STATIC BOOLEAN NusbRcgSet (UINT32 CmdOff, UINT32 CfgOff, UINT32 CfgVal) {
  UINT32 I;
  NusbWr32 (NUSB_GCC_PA + CfgOff, CfgVal);
  NusbMask32 (NUSB_GCC_PA + CmdOff, 1U, 1U);
  for (I = 0; I < 1000; ++I) {
    if (!(NusbRd32 (NUSB_GCC_PA + CmdOff) & 1U)) return TRUE;
    MicroSecondDelay (1);
  }
  return FALSE;
}

STATIC BOOLEAN NusbCbcrEnable (UINT32 Off, BOOLEAN Poll) {
  UINT32 I;
  NusbMask32 (NUSB_GCC_PA + Off, 3U, 1U); // CLK_ENABLE=1, HW_CTL=0 (force active)
  if (!Poll) {
    MicroSecondDelay (10);
    return TRUE;
  }
  for (I = 0; I < 2000; ++I) {
    if (!(NusbRd32 (NUSB_GCC_PA + Off) & 0x80000000U)) return TRUE;
    MicroSecondDelay (5);
  }
  return FALSE;
}

// ---- M31 eUSB2 PHY helper ----
STATIC VOID NusbPhyMask (UINT32 Off, UINT32 Mask, UINT32 ValShifted) {
  NusbMask32 (NUSB_M31_PHY_PA + Off, Mask, ValShifted);
}

// ---- Xiaomi 17 Ultra SM8850 USB3 QMP Combo PHY (/soc/ssphy@88e8000) init ----
// Exact 166-pair qcom,qmp-phy-init-seq + eye-seq from N0 live.dtb + factory phy-msm-ssusb-qmp.ko!
STATIC BOOLEAN NusbInitQmpUsb3Phy (VOID) {
  static CONST struct { UINT16 Off; UINT8 Val; } Seq[168] = {
    {0x1000, 0xc0}, {0x1004, 0x01}, {0x1010, 0x02}, {0x1014, 0x16}, {0x1018, 0x36}, {0x101c, 0x04},
    {0x1020, 0x16}, {0x1024, 0x41}, {0x1028, 0x41}, {0x102c, 0x00}, {0x1030, 0x55}, {0x1034, 0x75},
    {0x1038, 0x01}, {0x103c, 0x01}, {0x1048, 0x25}, {0x104c, 0x02}, {0x1050, 0x5c}, {0x1054, 0x0f},
    {0x1058, 0x5c}, {0x105c, 0x0f}, {0x1060, 0xc0}, {0x1064, 0x01}, {0x1070, 0x02}, {0x1074, 0x16},
    {0x1078, 0x36}, {0x1080, 0x08}, {0x1084, 0x1a}, {0x1088, 0x41}, {0x108c, 0x00}, {0x1090, 0x55},
    {0x1094, 0x75}, {0x1098, 0x01}, {0x10a8, 0x25}, {0x10ac, 0x02}, {0x10bc, 0x0a}, {0x10c0, 0x01},
    {0x10cc, 0x62}, {0x10d0, 0x02}, {0x10e8, 0x0c}, {0x1110, 0x1a}, {0x1124, 0x14}, {0x1140, 0x04},
    {0x1170, 0x20}, {0x1174, 0x16}, {0x11a4, 0xb6}, {0x11a8, 0x4a}, {0x11ac, 0x36}, {0x11b4, 0x0c},
    {0x1434, 0x00}, {0x1438, 0x00}, {0x143c, 0x1f}, {0x1440, 0x09}, {0x1484, 0xf5}, {0x148c, 0x11},
    {0x1490, 0x31}, {0x1494, 0x5f}, {0x14a4, 0x12}, {0x14e4, 0x21}, {0x1608, 0x0a}, {0x1614, 0x06},
    {0x1630, 0x2f}, {0x1634, 0x7f}, {0x163c, 0xff}, {0x1640, 0x0f}, {0x1644, 0x99}, {0x164c, 0x08},
    {0x1650, 0x08}, {0x1654, 0x00}, {0x1658, 0x0a}, {0x1660, 0x20}, {0x16d4, 0x54}, {0x16d8, 0x0f},
    {0x16dc, 0x13}, {0x16ec, 0x0e}, {0x16f0, 0x4a}, {0x16f4, 0x0a}, {0x16f8, 0x07}, {0x16fc, 0x00},
    {0x1710, 0x27}, {0x1718, 0x0c}, {0x171c, 0x04}, {0x1724, 0x0e}, {0x175c, 0x3f}, {0x1760, 0xbf},
    {0x1764, 0xff}, {0x1768, 0xdf}, {0x176c, 0xed}, {0x1770, 0x19}, {0x1774, 0x09}, {0x1778, 0x91},
    {0x177c, 0xb7}, {0x1780, 0xaa}, {0x17a0, 0x04}, {0x17a4, 0x38}, {0x17a8, 0x0c}, {0x17b0, 0x10},
    {0x17e4, 0x14}, {0x17f8, 0x08}, {0x1834, 0x00}, {0x1838, 0x00}, {0x183c, 0x1f}, {0x1840, 0x09},
    {0x1884, 0xf5}, {0x188c, 0x11}, {0x1890, 0x31}, {0x1894, 0x5f}, {0x18a4, 0x12}, {0x18e4, 0x05},
    {0x1a08, 0x0a}, {0x1a14, 0x06}, {0x1a30, 0x2f}, {0x1a34, 0x7f}, {0x1a3c, 0xff}, {0x1a40, 0x0f},
    {0x1a44, 0x99}, {0x1a4c, 0x08}, {0x1a50, 0x08}, {0x1a54, 0x00}, {0x1a58, 0x0a}, {0x1a60, 0x20},
    {0x1ad4, 0x54}, {0x1ad8, 0x0f}, {0x1adc, 0x13}, {0x1aec, 0x0e}, {0x1af0, 0x4a}, {0x1af4, 0x0a},
    {0x1af8, 0x07}, {0x1afc, 0x00}, {0x1b10, 0x27}, {0x1b18, 0x0c}, {0x1b1c, 0x04}, {0x1b24, 0x0e},
    {0x1b5c, 0x3f}, {0x1b60, 0xbf}, {0x1b64, 0xff}, {0x1b68, 0xdf}, {0x1b6c, 0xed}, {0x1b70, 0x19},
    {0x1b74, 0x09}, {0x1b78, 0x91}, {0x1b7c, 0xb7}, {0x1b80, 0xaa}, {0x1ba0, 0x04}, {0x1ba4, 0x38},
    {0x1ba8, 0x0c}, {0x1bb0, 0x10}, {0x1be4, 0x14}, {0x1bf8, 0x08}, {0x1ec4, 0xc4}, {0x1ec8, 0x89},
    {0x1ecc, 0x20}, {0x1ed8, 0x13}, {0x1edc, 0x21}, {0x1f88, 0x55}, {0x1f90, 0xe7}, {0x1f94, 0x03},
    {0x1fb0, 0x0a}, {0x1fc0, 0x88}, {0x1fc4, 0x13}, {0x1fd0, 0x0c}, {0x1fdc, 0x4b}, {0x1fec, 0x10},
    {0x2118, 0xf8}, {0x213c, 0x07}, {0x2140, 0x40}, {0x2144, 0x00},
    {0x1f38, 0x1f}, {0x1f6c, 0x17}
  };
  UINT32 I;

  // Ensure USB3 PHY GDSC & TCSR USB3 refclk are enabled
  NusbMask32 (NUSB_GCC_PA + NUSB_GCC_U3_GDSCR, 3U, 0U);
  for (I = 0; I < 500; ++I) {
    if (NusbRd32 (NUSB_GCC_PA + NUSB_GCC_U3_CFGGDSC) & (1U << 16)) break;
    MicroSecondDelay (100);
  }
  NusbMask32 (NUSB_TCSR_USB3_REF, 1U, 1U);
  MicroSecondDelay (50);

  // Exact reset order from factory phy-msm-ssusb-qmp.ko (msm_ssphy_qmp_init 0xd48..0xd74)
  NusbWr32 (NUSB_GCC_PA + NUSB_GCC_U3DP_BCR, 1U);  // global_phy_reset assert
  NusbWr32 (NUSB_GCC_PA + NUSB_GCC_U3PHY_BCR, 1U); // phy_reset assert
  MicroSecondDelay (100);
  NusbWr32 (NUSB_GCC_PA + NUSB_GCC_U3PHY_BCR, 0U); // phy_reset deassert
  NusbWr32 (NUSB_GCC_PA + NUSB_GCC_U3DP_BCR, 0U);  // global_phy_reset deassert
  MicroSecondDelay (100);

  // DP_COM & USB3 PCS power-up sequence (exact offsets from N0 live.dtb qcom,qmp-phy-reg-offset)
  NusbWr32 (NUSB_QMP_PHY_PA + 0x0004U, 0x01U); // DP_COM_SW_RESET = 1
  NusbWr32 (NUSB_QMP_PHY_PA + 0x0004U, 0x00U); // DP_COM_SW_RESET = 0
  NusbWr32 (NUSB_QMP_PHY_PA + 0x001cU, 0x0fU); // DP_COM_RESET_OVRD_CTRL = 0xf
  NusbWr32 (NUSB_QMP_PHY_PA + 0x0010U, 0x02U); // DP_COM_TYPEC_CTRL = 2 (SW_PORTSELECT_MUX)
  NusbWr32 (NUSB_QMP_PHY_PA + 0x0000U, 0x03U); // DP_COM_POWER_DOWN_CTRL = 3
  (VOID)NusbRd32 (NUSB_QMP_PHY_PA + 0x0000U);
  NusbWr32 (NUSB_QMP_PHY_PA + 0x001cU, 0x00U); // release DP_COM_RESET_OVRD_CTRL
  NusbWr32 (NUSB_QMP_PHY_PA + 0x0008U, 0x01U); // DP_COM_PHY_MODE_CTRL = 1 (USB3)
  NusbWr32 (NUSB_QMP_PHY_PA + 0x1e40U, 0x01U); // PCS_POWER_DOWN_CONTROL = 1

  for (I = 0; I < 168; ++I) {
    NusbWr32 (NUSB_QMP_PHY_PA + Seq[I].Off, Seq[I].Val);
  }

  NusbWr32 (NUSB_QMP_PHY_PA + 0x1e00U, 0x00U); // PCS_SW_RESET = 0
  NusbWr32 (NUSB_QMP_PHY_PA + 0x1e44U, 0x03U); // PCS_START_CONTROL = SERDES_START | PCS_START

  // Poll PCS_STATUS (0x1e14) bit 6 (PHYSTATUS) == 0
  for (I = 0; I < 2000; ++I) {
    if (!(NusbRd32 (NUSB_QMP_PHY_PA + 0x1e14U) & 0x40U)) break;
    MicroSecondDelay (5);
  }

  // Select QMP USB3 PHY PIPE clock (pmux=0) and wait for pclk (0x39070) CLK_OFF==0!
  NusbWr32 (NUSB_GCC_PA + NUSB_GCC_PIPE_MUX, 0U);
  MicroSecondDelay (50);
  return NusbCbcrEnable (NUSB_GCC_PIPE_CBCR, TRUE);
}

STATIC VOID NezhaColdUsbBringup (VOID) {
  EFI_CPU_ARCH_PROTOCOL *Cpu = NULL;
  EFI_STATUS St;
  UINT32 I, V, Gid = 0, Gctl = 0;
  UINT32 MapMask = 0, PreClkMask = 0, RailMask = 0, RcgMask = 0, Clk2Mask = 0;
  UINT32 PreCfg = 0, PreGdsc = 0, PreBcr = 0, RscId = 0;
  UINT16 RptrApid = 0xffffU;
  UINT8 RptrOwn = 0xffU, RptrSt = 0;
  CHAR8 Line[160];
  static CONST UINT32 Cbcrs[7] = {
    NUSB_GCC_CFG_NOC, NUSB_GCC_AGGRE_AXI, NUSB_GCC_MASTER,
    NUSB_GCC_SLEEP, NUSB_GCC_MOCK_UTMI, NUSB_GCC_PHY_AUX, NUSB_GCC_COM_AUX
  };
  static CONST struct { UINT64 Base; UINT64 Size; } Maps[11] = {
    {NUSB_GCC_PA,       0x00100000ULL},
    {NUSB_TCSR_DYN_PA,  0x00001000ULL},
    {NUSB_TCSRCC_PA,    0x00001000ULL},
    {NUSB_M31_PHY_PA,   0x00001000ULL},
    {NUSB_QMP_PHY_PA,   0x00004000ULL},
    {NUSB_DWC3_PA,      0x00100000ULL},
    {NUSB_SPMI_CORE_PA, 0x00040000ULL},
    {NUSB_SPMI_OBS_PA,  0x00400000ULL},
    {NUSB_SPMI_WR_PA,   0x00400000ULL},
    {NUSB_RSC_DRV2_PA,  0x00010000ULL},
    {NUSB_CMDDB_PA,     0x00020000ULL},
  };

  St = gBS->LocateProtocol ((EFI_GUID *)&mUsbCpuArchGuid, NULL, (VOID **)&Cpu);
  if (EFI_ERROR (St) || !Cpu) {
    AsciiSPrint (Line, sizeof (Line), "NUSB: CpuArchProtocol missing st=%r", St);
    NusbConLine (Line);
    gBS->Stall (4000000);
    return;
  }

  // 1. Map all required SM8850 USB/GCC/PHY/QMP/SPMI/RPMh MMIO regions
  for (I = 0; I < 11; ++I) {
    St = NusbMapMmio (Cpu, Maps[I].Base, Maps[I].Size, EFI_MEMORY_UC | EFI_MEMORY_XP);
    if (!EFI_ERROR (St)) {
      MapMask |= (1U << I);
    } else {
      AsciiSPrint (Line, sizeof (Line), "NUSB: MAP FAIL idx=%u pa=0x%Lx sz=0x%Lx st=%r",
                   I, Maps[I].Base, Maps[I].Size, St);
      NusbConLine (Line);
    }
  }
  if (MapMask != 0x7ffU) {
    AsciiSPrint (Line, sizeof (Line), "NUSB: map=0x%x incomplete; skipping cold USB init", MapMask);
    NusbConLine (Line);
    gBS->Stall (5000000);
    return;
  }

#ifdef NUSB_DUMP_ONLY
  {
    UINT32 Q2Bcr = NusbRd32 (NUSB_GCC_PA + NUSB_GCC_QUSB2_BCR);
    PreCfg = NusbRd32 (NUSB_GCC_PA + NUSB_GCC_CFG_GDSCR);
    PreGdsc = NusbRd32 (NUSB_GCC_PA + NUSB_GCC_GDSCR);
    PreBcr = NusbRd32 (NUSB_GCC_PA + NUSB_GCC_BCR);
    if (gST && gST->ConOut) gST->ConOut->ClearScreen (gST->ConOut);
    NusbConLine ("=== SM8850 USB READ-ONLY REGISTER SNAPSHOT (15s) ===");
    AsciiSPrint (Line, sizeof (Line), "GCC0 bcr=%08x gdsc=%08x cfg=%08x mst=%08x slp=%08x utm=%08x",
                 PreBcr, PreGdsc, PreCfg,
                 NusbRd32 (NUSB_GCC_PA + 0x39018U),
                 NusbRd32 (NUSB_GCC_PA + 0x39028U),
                 NusbRd32 (NUSB_GCC_PA + 0x3902cU));
    NusbConLine (Line);
    AsciiSPrint (Line, sizeof (Line), "GCC1 mcmd=%08x mcfg=%08x ucmd=%08x ucfg=%08x pdiv=%08x paux=%08x",
                 NusbRd32 (NUSB_GCC_PA + 0x39034U),
                 NusbRd32 (NUSB_GCC_PA + 0x39038U),
                 NusbRd32 (NUSB_GCC_PA + 0x3904cU),
                 NusbRd32 (NUSB_GCC_PA + 0x39050U),
                 NusbRd32 (NUSB_GCC_PA + 0x39064U),
                 NusbRd32 (NUSB_GCC_PA + 0x39068U));
    NusbConLine (Line);
    AsciiSPrint (Line, sizeof (Line), "GCC2 caux=%08x pclk=%08x pmux=%08x acmd=%08x acfg=%08x cnoc=%08x",
                 NusbRd32 (NUSB_GCC_PA + 0x3906cU),
                 NusbRd32 (NUSB_GCC_PA + 0x39070U),
                 NusbRd32 (NUSB_GCC_PA + 0x39074U),
                 NusbRd32 (NUSB_GCC_PA + 0x39078U),
                 NusbRd32 (NUSB_GCC_PA + 0x3907cU),
                 NusbRd32 (NUSB_GCC_PA + 0x39090U));
    NusbConLine (Line);
    AsciiSPrint (Line, sizeof (Line), "GCC3 aggr=%08x q2bcr=%08x u3gd=%08x u3cf=%08x gpl0=%08x",
                 NusbRd32 (NUSB_GCC_PA + 0x39094U), Q2Bcr,
                 NusbRd32 (NUSB_GCC_PA + 0x50018U),
                 NusbRd32 (NUSB_GCC_PA + 0x5001cU),
                 NusbRd32 (NUSB_GCC_PA + 0x52020U));
    NusbConLine (Line);
    AsciiSPrint (Line, sizeof (Line), "TCSR dyn=%08x ref=%08x",
                 NusbRd32 (NUSB_TCSR_DYN_PA), NusbRd32 (NUSB_TCSR_USB2_REF));
    NusbConLine (Line);
    if (!(Q2Bcr & 1U)) {
      AsciiSPrint (Line, sizeof (Line), "PHY0 3c=%02x 50=%02x 54=%02x 64=%02x 94=%02x b8=%02x",
                   NusbRd32 (NUSB_M31_PHY_PA + 0x3cU) & 0xffU,
                   NusbRd32 (NUSB_M31_PHY_PA + 0x50U) & 0xffU,
                   NusbRd32 (NUSB_M31_PHY_PA + 0x54U) & 0xffU,
                   NusbRd32 (NUSB_M31_PHY_PA + 0x64U) & 0xffU,
                   NusbRd32 (NUSB_M31_PHY_PA + 0x94U) & 0xffU,
                   NusbRd32 (NUSB_M31_PHY_PA + 0xb8U) & 0xffU);
      NusbConLine (Line);
      AsciiSPrint (Line, sizeof (Line), "PHY1 154=%02x 15c=%02x 168=%02x 16c=%02x 17c=%02x 1a8=%02x",
                   NusbRd32 (NUSB_M31_PHY_PA + 0x154U) & 0xffU,
                   NusbRd32 (NUSB_M31_PHY_PA + 0x15cU) & 0xffU,
                   NusbRd32 (NUSB_M31_PHY_PA + 0x168U) & 0xffU,
                   NusbRd32 (NUSB_M31_PHY_PA + 0x16cU) & 0xffU,
                   NusbRd32 (NUSB_M31_PHY_PA + 0x17cU) & 0xffU,
                   NusbRd32 (NUSB_M31_PHY_PA + 0x1a8U) & 0xffU);
      NusbConLine (Line);
    } else {
      NusbConLine ("PHY  IN RESET (q2bcr=1)");
    }
    if ((PreCfg & (1U << 16)) && !(PreGdsc & 3U) && !(PreBcr & 1U)) {
      AsciiSPrint (Line, sizeof (Line), "QSCR 00=%08x 08=%08x 0c=%08x 10=%08x 28=%08x 30=%08x 5c=%08x",
                   NusbRd32 (NUSB_DWC3_PA + 0x0f8800U),
                   NusbRd32 (NUSB_DWC3_PA + 0x0f8808U),
                   NusbRd32 (NUSB_DWC3_PA + 0x0f880cU),
                   NusbRd32 (NUSB_DWC3_PA + 0x0f8810U),
                   NusbRd32 (NUSB_DWC3_PA + 0x0f8828U),
                   NusbRd32 (NUSB_DWC3_PA + 0x0f8830U),
                   NusbRd32 (NUSB_DWC3_PA + 0x0f885cU));
      NusbConLine (Line);
      AsciiSPrint (Line, sizeof (Line), "DWC0 s0=%08x s1=%08x gctl=%08x gsts=%08x id=%08x guctl=%08x",
                   NusbRd32 (NUSB_DWC3_PA + 0x0c100U),
                   NusbRd32 (NUSB_DWC3_PA + 0x0c104U),
                   NusbRd32 (NUSB_DWC3_PA + 0x0c110U),
                   NusbRd32 (NUSB_DWC3_PA + 0x0c118U),
                   NusbRd32 (NUSB_DWC3_PA + 0x0c120U),
                   NusbRd32 (NUSB_DWC3_PA + 0x0c12cU));
      NusbConLine (Line);
      AsciiSPrint (Line, sizeof (Line), "DWC1 u2=%08x u3=%08x fl=%08x dcfg=%08x dctl=%08x dsts=%08x",
                   NusbRd32 (NUSB_DWC3_PA + 0x0c200U),
                   NusbRd32 (NUSB_DWC3_PA + 0x0c2c0U),
                   NusbRd32 (NUSB_DWC3_PA + 0x0c630U),
                   NusbRd32 (NUSB_DWC3_PA + 0x0c700U),
                   NusbRd32 (NUSB_DWC3_PA + 0x0c704U),
                   NusbRd32 (NUSB_DWC3_PA + 0x0c70cU));
      NusbConLine (Line);
    } else {
      NusbConLine ("DWC3 POWER/RESET OFF");
    }
    // APPS SMMU 0x15000000 SID 0x40 scan
    {
      UINT64 Smmu = 0x15000000ULL;
      UINT32 Cr0 = NusbRd32 (Smmu + 0x00U);
      UINT32 Cr2 = NusbRd32 (Smmu + 0x08U);
      UINT32 Id0 = NusbRd32 (Smmu + 0x20U);
      UINT32 Id1 = NusbRd32 (Smmu + 0x24U);
      UINT32 Groups = Id0 & 0xffU;
      UINT32 Pages = 1U << (((Id1 >> 28) & 7U) + 1U);
      UINT32 Shift = (Id1 >> 31) ? 16U : 12U;
      UINT32 Hits = 0;
      AsciiSPrint (Line, sizeof (Line), "SMMU cr0=%08x cr2=%08x id0=%08x id1=%08x", Cr0, Cr2, Id0, Id1);
      NusbConLine (Line);
      for (I = 0; I < Groups && I < 128U; ++I) {
        UINT32 Smr = NusbRd32 (Smmu + 0x800U + 4U * I);
        UINT32 S2cr = NusbRd32 (Smmu + 0xc00U + 4U * I);
        BOOLEAN Exid = ((Cr0 >> 3) & 1U) != 0;
        BOOLEAN Val = Exid ? ((S2cr & (1U << 10)) != 0) : ((Smr & 0x80000000U) != 0);
        UINT32 Mask = (Smr >> 16) & (Exid ? 0xffffU : 0x7fffU);
        UINT32 Sid = Smr & (Exid ? 0xffffU : 0x7fffU);
        if (!Val || ((Sid ^ 0x40U) & ~Mask)) continue;
        UINT32 Cb = S2cr & 0xffU;
        UINT64 Gr1 = Smmu + (1ULL << Shift);
        UINT64 Cbb = Smmu + (((UINT64)Pages + Cb) << Shift);
        AsciiSPrint (Line, sizeof (Line), "SID40 slot=%u smr=%08x s2cr=%08x cbar=%08x sctlr=%08x fsr=%08x",
                     I, Smr, S2cr, NusbRd32 (Gr1 + 4U * Cb), NusbRd32 (Cbb), NusbRd32 (Cbb + 0x58U));
        NusbConLine (Line);
        ++Hits;
      }
      if (!Hits) NusbConLine ("SID40 NO MATCHING SMR SLOT");
    }
    gBS->Stall (15000000);
    return;
  }
#endif

  // 2. Check GCC/GDSC/CBCR + PIPE_CLK + TCSR_USB2_REF + M31 PHY state.
  //    PROVEN BIT-FOR-BIT via 40-register fastboot vs cold boot_b snapshot (2026-12-10):
  //    - On fastboot:   pclk(0x39070)=0x08000001 (CLK_OFF=0, QMP USB3 PHY running!),
  //                     tcsr_ref(0x01fd505c)=1, phy54=0x6B, phy_b8=0x01, gctl=0x00102005.
  //    - On cold boot_b: pclk(0x39070)=0x88000001 (CLK_OFF=1, QMP USB3 PHY DEAD!!),
  //                     tcsr_ref(0x01fd505c)=0, phy54=0x48, phy_b8=0x00, gctl=0x00102004,
  //                     pmux(0x39074)=0, qscr08(0x0a6f8808)=0x00000004.
  //    - If fastboot already qualified EVERYTHING (incl. pclk CLK_OFF==0 & tcsr_ref==1
  //      & phy_b8==1), do ZERO writes (100% read-only fast-path, proven by fb001/dump-fb2).
  //    - On cold boot_b (pclk CLK_OFF==1 or tcsr_ref==0 or phy_b8==0):
  //      1) Switch GCC_USB3_PRIM_PHY_PIPE_CLK_SRC (0x39074) = 2 (BI_TCXO) so pclk (0x39070)
  //         transitions from 0x88000001 (CLK_OFF=1) to 0x08000001 (CLK_OFF=0, RUNNING!).
  //      2) Vote 5 RPMh rails, enable TCSR_USB2_REF (0x01fd505c=1), init factory M31 eUSB2 PHY.
  //      3) Pair pmux=2 with QSCR_GENCFG (0x0a6f8808) PIPE_UTMI_CLK_SEL|PIPE3_PHYSTATUS_SW (0x9).
  //      4) Set QSCR_HSPHY VBUS, GUSB2CFG awake (0x00102400), GCTL DEVICE|DSBLCLKGTNG (0x00102005),
  //         DCFG HS, DCTL.CSFTRST + wait DEVCTRLHLT=1.
  //      NEVER collapse an already-on GDSC or assert GCC_USB30_PRIM_BCR=1 or CORESOFTRESET!
  {
    BOOLEAN AllClkOn = TRUE;
    BOOLEAN CoreReady = FALSE;
    UINT32 PrePclk = NusbRd32 (NUSB_GCC_PA + NUSB_GCC_PIPE_CBCR);
    UINT32 PreRef = NusbRd32 (NUSB_TCSR_USB2_REF);
    UINT32 PreQ2Bcr = NusbRd32 (NUSB_GCC_PA + NUSB_GCC_QUSB2_BCR);
    UINT32 PrePhyB8 = (!(PreQ2Bcr & 1U)) ? (NusbRd32 (NUSB_M31_PHY_PA + 0xb8U) & 0xffU) : 0U;

    PreCfg = NusbRd32 (NUSB_GCC_PA + NUSB_GCC_CFG_GDSCR);
    PreGdsc = NusbRd32 (NUSB_GCC_PA + NUSB_GCC_GDSCR);
    PreBcr = NusbRd32 (NUSB_GCC_PA + NUSB_GCC_BCR);
    for (I = 0; I < 7; ++I) {
      UINT32 Cv = NusbRd32 (NUSB_GCC_PA + Cbcrs[I]);
      BOOLEAN On = ((Cv & 1U) != 0) && ((Cv & 0x80000000U) == 0);
      if (On) PreClkMask |= (1U << I);
      else AllClkOn = FALSE;
    }
    if ((PreCfg & (1U << 16)) && !(PreGdsc & 3U) && !(PreBcr & 1U) && AllClkOn) {
      Gid = NusbRd32 (NUSB_DWC3_PA + NUSB_DWC3_GSNPSID);
      Gctl = NusbRd32 (NUSB_DWC3_PA + NUSB_DWC3_GCTL);
      if (((Gid & 0xffff0000U) == 0x55330000U) || ((Gid & 0xffff0000U) == 0x33310000U)) {
        CoreReady = TRUE;
        // True fastboot fast-path: pclk MUST be running (bit31==0), TCSR refclk ON, M31 PHY initialized!
        if (((PrePclk & 0x80000000U) == 0) && ((PreRef & 1U) != 0) && ((PrePhyB8 & 1U) != 0) &&
            (((Gctl >> 12) & 3U) == 2U)) {
#if defined(NUSB_TEST_STAGE) && (NUSB_TEST_STAGE == 10)
          // Stage 10 test on fastboot: switch pmux=2 (BI_TCXO) + QSCR 08 |= 0x9 + Stage 4 DWC3!
          NusbMask32 (NUSB_DWC3_PA + NUSB_DWC3_DCTL, 1U << 31, 0U);
          MicroSecondDelay (2000);
          NusbWr32 (NUSB_GCC_PA + NUSB_GCC_PIPE_MUX, 2U);
          MicroSecondDelay (50);
          (VOID)NusbCbcrEnable (NUSB_GCC_PIPE_CBCR, TRUE);
          NusbMask32 (NUSB_DWC3_PA + NUSB_QSCR_GENCFG, 1U << 8, 1U << 8);
          MicroSecondDelay (100);
          NusbMask32 (NUSB_DWC3_PA + NUSB_QSCR_GENCFG, (1U << 0) | (1U << 3), (1U << 0) | (1U << 3));
          MicroSecondDelay (100);
          NusbMask32 (NUSB_DWC3_PA + NUSB_QSCR_GENCFG, 1U << 8, 0U);
          MicroSecondDelay (100);
          NusbMask32 (NUSB_DWC3_PA + NUSB_QSCR_HSPHY, (1U << 20) | (1U << 28), (1U << 20) | (1U << 28));
          NusbMask32 (NUSB_DWC3_PA + NUSB_DWC3_GUSB2CFG, (1U << 6) | (1U << 8), 0U);
          NusbMask32 (NUSB_DWC3_PA + NUSB_DWC3_GCTL, (3U << 12) | (1U << 1) | 1U, (2U << 12) | 1U);
          MicroSecondDelay (10000);
          NusbMask32 (NUSB_DWC3_PA + NUSB_DWC3_DCFG, 0x3ffU, 0U);
          NusbMask32 (NUSB_DWC3_PA + NUSB_DWC3_DCTL, (1U << 30) | (1U << 31), 1U << 30);
          for (I = 0; I < 200; ++I) {
            if (!(NusbRd32 (NUSB_DWC3_PA + NUSB_DWC3_DCTL) & (1U << 30))) break;
            MicroSecondDelay (100);
          }
          for (I = 0; I < 200; ++I) {
            V = NusbRd32 (NUSB_DWC3_PA + NUSB_DWC3_DSTS);
            if (V & (1U << 22)) break;
            MicroSecondDelay (100);
          }
          return;
#elif defined(NUSB_TEST_STAGE) && (NUSB_TEST_STAGE == 11)
          // Stage 11 test on fastboot: switch pmux=2 (BI_TCXO) WITHOUT QSCR 08 |= 0x9 + Stage 4 DWC3!
          NusbMask32 (NUSB_DWC3_PA + NUSB_DWC3_DCTL, 1U << 31, 0U);
          MicroSecondDelay (2000);
          NusbWr32 (NUSB_GCC_PA + NUSB_GCC_PIPE_MUX, 2U);
          MicroSecondDelay (50);
          (VOID)NusbCbcrEnable (NUSB_GCC_PIPE_CBCR, TRUE);
          NusbMask32 (NUSB_DWC3_PA + NUSB_QSCR_HSPHY, (1U << 20) | (1U << 28), (1U << 20) | (1U << 28));
          NusbMask32 (NUSB_DWC3_PA + NUSB_DWC3_GUSB2CFG, (1U << 6) | (1U << 8), 0U);
          NusbMask32 (NUSB_DWC3_PA + NUSB_DWC3_GCTL, (3U << 12) | (1U << 1) | 1U, (2U << 12) | 1U);
          MicroSecondDelay (10000);
          NusbMask32 (NUSB_DWC3_PA + NUSB_DWC3_DCFG, 0x3ffU, 0U);
          NusbMask32 (NUSB_DWC3_PA + NUSB_DWC3_DCTL, (1U << 30) | (1U << 31), 1U << 30);
          for (I = 0; I < 200; ++I) {
            if (!(NusbRd32 (NUSB_DWC3_PA + NUSB_DWC3_DCTL) & (1U << 30))) break;
            MicroSecondDelay (100);
          }
          for (I = 0; I < 200; ++I) {
            V = NusbRd32 (NUSB_DWC3_PA + NUSB_DWC3_DSTS);
            if (V & (1U << 22)) break;
            MicroSecondDelay (100);
          }
          return;
#elif defined(NUSB_TEST_STAGE) && (NUSB_TEST_STAGE == 12)
          // Stage 12 test on fastboot: actively KILL BOTH QMP USB3 PHY (pclk -> 0x88000001!)
          // and M31 eUSB2 PHY (exact boot_b dead-pclk state!), then run our unified QMP + M31 + DWC3 bringup!
          NusbMask32 (NUSB_DWC3_PA + NUSB_DWC3_DCTL, 1U << 31, 0U);
          MicroSecondDelay (2000);
          NusbWr32 (NUSB_GCC_PA + NUSB_GCC_U3DP_BCR, 1U);
          NusbWr32 (NUSB_GCC_PA + NUSB_GCC_U3PHY_BCR, 1U);
          NusbWr32 (NUSB_GCC_PA + NUSB_GCC_QUSB2_BCR, 1U);
          NusbMask32 (NUSB_TCSR_USB3_REF, 1U, 0U);
          NusbMask32 (NUSB_TCSR_USB2_REF, 1U, 0U);
          MicroSecondDelay (2000);
          goto step_pipe_and_phy;
#else
          DEBUG ((DEBUG_ERROR, "NUSB: fastboot USB fully qualified (pclk=%x ref=%x b8=%x id=%x gctl=%x)\n",
                  PrePclk, PreRef, PrePhyB8, Gid, Gctl));
          return;
#endif
        }
      }
    }
    if (CoreReady) {
      NusbMask32 (NUSB_DWC3_PA + NUSB_DWC3_DCTL, 1U << 31, 0U);
      MicroSecondDelay (2000);
      goto step_pipe_and_phy;
    }
  }

  // 3. Full GCC/GDSC bringup ONLY if power domain / clocks / DWC3 were actually OFF
  NusbMask32 (NUSB_GCC_PA + 0x52020U, 1U, 1U); // vote GCC_GPLL0
  NusbMask32 (NUSB_GCC_PA + NUSB_GCC_GDSCR, 3U, 0U); // clear SW_COLLAPSE & HW_CONTROL
  for (I = 0; I < 500; ++I) {
    if (NusbRd32 (NUSB_GCC_PA + NUSB_GCC_CFG_GDSCR) & (1U << 16)) break;
    MicroSecondDelay (100);
  }
  if (PreBcr & 1U) {
    NusbWr32 (NUSB_GCC_PA + NUSB_GCC_BCR, 0U);
    MicroSecondDelay (200);
  }
  if (NusbRcgSet (NUSB_GCC_MST_CMD,  NUSB_GCC_MST_CFG,  0x00100105U)) RcgMask |= 1U;
  if (NusbRcgSet (NUSB_GCC_UTMI_CMD, NUSB_GCC_UTMI_CFG, 0x00100001U)) RcgMask |= 2U;
  if (NusbRcgSet (NUSB_GCC_AUX_CMD,  NUSB_GCC_AUX_CFG,  0x00100001U)) RcgMask |= 4U;
  for (I = 0; I < 7; ++I) {
    if (NusbCbcrEnable (Cbcrs[I], TRUE)) Clk2Mask |= (1U << I);
  }

step_pipe_and_phy:
  // 4. RPMh power rails for BOTH USB3 QMP PHY (L4F/L1D) & M31 eUSB2 PHY & PMIH010X repeater
  RscId = NusbRd32 (NUSB_RSC_DRV2_PA + 0);
  if (NusbVoteRail ("L4F_E0",  880))  RailMask |= (1U << 0);
  if (NusbVoteRail ("L1D_E0",  1200)) RailMask |= (1U << 1);
  if (NusbVoteRail ("L3D_E0",  880))  RailMask |= (1U << 2);
  if (NusbVoteRail ("L15B_E0", 1800)) RailMask |= (1U << 3);
  if (NusbVoteRail ("L5B_E0",  3104)) RailMask |= (1U << 4);
  MicroSecondDelay (2000);

  // 5. Bring up real USB3 QMP Combo PHY (/soc/ssphy@88e8000) so pclk (0x39070) runs at 0x08000001
  //    with pmux=0 and QSCR 08=0x00000004 (matching fastboot BIT-FOR-BIT; proven fb011 that pmux=2 breaks DWC3!)
  (VOID)NusbInitQmpUsb3Phy ();

  NusbMask32 (NUSB_TCSR_USB2_REF, 1U, 1U);
  MicroSecondDelay (50);

  // 6. PMIC eUSB2 Repeater (SPMI v8 Bus 1, PPID 0x7fd, dual-table EE0 guard)
  if (NusbSpmiBus1Find (0x7fdU, &RptrApid, &RptrOwn)) {
    if (RptrOwn == 0) {
      static CONST UINT8 Tune[12][2] = {
        {0x50, 0x00}, {0x51, 0x0e}, {0x52, 0x01}, {0x53, 0x07},
        {0x54, 0x03}, {0x55, 0x00}, {0x56, 0x00}, {0x57, 0x06},
        {0x58, 0x02}, {0x59, 0x03}, {0x5a, 0x01}, {0x5b, 0x02}
      };
      (VOID)NusbSpmiWrite8 (RptrApid, 0x46, 0x80);
      (VOID)NusbSpmiWrite8 (RptrApid, 0xe8, 0x00);
      (VOID)NusbSpmiWrite8 (RptrApid, 0xed, 0x00);
      for (I = 0; I < 12; ++I) {
        (VOID)NusbSpmiWrite8 (RptrApid, Tune[I][0], Tune[I][1]);
      }
    }
    for (I = 0; I < 1000; ++I) {
      if (NusbSpmiRead8 (RptrApid, 0x08, &RptrSt) && (RptrSt & 0x80U)) break;
      MicroSecondDelay (10);
    }
  }

  // 7. QUSB2 PHY BCR reset + Xiaomi 17 Ultra factory phy-msm-m31-eusb2.ko init (fb009-proven!)
  NusbWr32 (NUSB_GCC_PA + NUSB_GCC_QUSB2_BCR, 1U);
  MicroSecondDelay (1200);
  NusbWr32 (NUSB_GCC_PA + NUSB_GCC_QUSB2_BCR, 0U);
  MicroSecondDelay (100);

  // setup_seq (4 entries)
  NusbPhyMask (0x94,  1U << 1, 1U << 1); // CFG0.UTMI_PHY_CMN_CTRL_OVERRIDE_EN = 1
  NusbPhyMask (0x50,  1U << 1, 1U << 1); // UTMI_CTRL5.POR = 1
  NusbPhyMask (0x54,  1U << 0, 1U << 0); // HS_PHY_CTRL_COMMON0.PHY_ENABLE = 1
  NusbPhyMask (0xb8,  1U << 0, 1U << 0); // FSEL_SEL = 1
  NusbPhyMask (0x54,  0x70U,   (NUSB_PHY_FSEL & 7U) << 4); // FSEL=6 (38.4 MHz -> 0x6B matching fastboot!)
  // override_seq (matching fastboot snapshot: 15c=0, 168=0, 16c=0, 17c=7, 1a8=0)
  NusbPhyMask (0x16c, 0x0cU,   0U);      // HSTX_PE = 0
  NusbPhyMask (0x17c, 0x0fU,   7U);      // HSTX_SWING = 7
  NusbPhyMask (0x168, 0x07U,   0U);      // HSTX_SLEW = 0
  NusbPhyMask (0x15c, 0x03U,   0U);      // PLL_LOCK_TIME = 0
  // reset_seq (8 entries)
  NusbPhyMask (0x64,  1U << 3, 1U << 3); // USB2_SUSPEND_N_SEL = 1
  NusbPhyMask (0x64,  1U << 2, 1U << 2); // USB2_SUSPEND_N = 1
  NusbPhyMask (0x3c,  1U << 0, 1U << 0); // UTMI_CTRL0.SLEEPM = 1
  NusbPhyMask (0x54,  1U << 1, 1U << 1); // SIDDQ_SEL = 1
  NusbPhyMask (0x54,  1U << 2, 0U);      // SIDDQ = 0
  NusbPhyMask (0x50,  1U << 1, 0U);      // UTMI_CTRL5.POR = 0
  NusbPhyMask (0x64,  1U << 3, 0U);      // USB2_SUSPEND_N_SEL = 0
  NusbPhyMask (0x94,  1U << 1, 0U);      // CFG0.UTMI_PHY_CMN_CTRL_OVERRIDE_EN = 0
  MicroSecondDelay (5000);

  // 8. Do NOT touch QSCR_GENCFG (0x0a6f8808) — keep fastboot's 0x00000004 (real QMP PIPE clock)!
  //    Match fastboot DWC3 registers (VBUS, GUSB2CFG=0x00102400, GCTL=0x00102005, DCFG HS, DCTL.CSFTRST)
  NusbMask32 (NUSB_DWC3_PA + NUSB_QSCR_HSPHY, (1U << 20) | (1U << 28), (1U << 20) | (1U << 28));
  Gid = NusbRd32 (NUSB_DWC3_PA + NUSB_DWC3_GSNPSID);
  if ((Gid & 0xffff0000U) == 0x55330000U || (Gid & 0xffff0000U) == 0x33310000U) {
    NusbMask32 (NUSB_DWC3_PA + NUSB_DWC3_GUSB2CFG, (1U << 6) | (1U << 8), 0U);
    NusbMask32 (NUSB_DWC3_PA + NUSB_DWC3_GCTL, (3U << 12) | (1U << 1) | 1U, (2U << 12) | 1U);
    MicroSecondDelay (10000);
    NusbMask32 (NUSB_DWC3_PA + NUSB_DWC3_DCFG, 0x3ffU, 0U);
    NusbMask32 (NUSB_DWC3_PA + NUSB_DWC3_DCTL, (1U << 30) | (1U << 31), 1U << 30);
    for (I = 0; I < 200; ++I) {
      if (!(NusbRd32 (NUSB_DWC3_PA + NUSB_DWC3_DCTL) & (1U << 30))) break;
      MicroSecondDelay (100);
    }
    for (I = 0; I < 200; ++I) {
      V = NusbRd32 (NUSB_DWC3_PA + NUSB_DWC3_DSTS);
      if (V & (1U << 22)) break; // DEVCTRLHLT = 1
      MicroSecondDelay (100);
    }
  }

  DEBUG ((DEBUG_ERROR, "NUSB: cold-init pclk=%x pmux=%x ref=%x phy54=%x qscr08=%x gctl=%x u2=%x dctl=%x dsts=%x\n",
          NusbRd32 (NUSB_GCC_PA + NUSB_GCC_PIPE_CBCR),
          NusbRd32 (NUSB_GCC_PA + NUSB_GCC_PIPE_MUX),
          NusbRd32 (NUSB_TCSR_USB2_REF),
          NusbRd32 (NUSB_M31_PHY_PA + 0x54U) & 0xffU,
          NusbRd32 (NUSB_DWC3_PA + NUSB_QSCR_GENCFG),
          NusbRd32 (NUSB_DWC3_PA + NUSB_DWC3_GCTL),
          NusbRd32 (NUSB_DWC3_PA + NUSB_DWC3_GUSB2CFG),
          NusbRd32 (NUSB_DWC3_PA + NUSB_DWC3_DCTL),
          NusbRd32 (NUSB_DWC3_PA + NUSB_DWC3_DSTS)));
  (VOID)PreClkMask;
  (VOID)RailMask;
  (VOID)RcgMask;
  (VOID)Clk2Mask;
  (VOID)RscId;
  (VOID)Gctl;
}

#endif // NEZHA_PINNED_USB_BRINGUP_H

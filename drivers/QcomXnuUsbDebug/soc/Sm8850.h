/* SPDX-License-Identifier: MIT
 * nezha SM8850 inherited-state profile. No cold PHY/GCC preparation.
 * DWC3/SMMU/SID: N0 live.dtb /soc/ssusb@a600000/dwc3@a600000:
 * reg=0xa600000; iommus=<&apps_smmu 0x40 0>; qsmmu-v500=0x15000000.
 * GCC: Linux gcc-kaanapali.c (local linux-sparse fb2c3f4), clk_branch2
 * master 39018, mock_utmi 3902c, sleep 39028, phy_aux 39068, com_aux 3906c.
 * usb30_prim_gdsc=39004 POLL_CFG_GDSCR, reset BCR=39000.
 * Board HS PHY is M31 eUSB2 + repeater: never use nabu femto preparation.
 * Access remains gated by inherited power/clocks; hardware not yet qualified.
 */
#ifndef QUD_SM8850_H
#define QUD_SM8850_H
#define QUD_SOC_NAME "sm8850-nezha-inherited"
/* Audio integration supplies the one SM8850 config mutex. No weak fallback. */
#define QUD_SM8850_COMMON_CONFIG 1
#define QUD_USB_VID 0x1209u
#define QUD_USB_PID 0x316du
#define QUD_USB_SERIAL "NezhaXnuDebug"
#define QUD_USB_PRODUCT "nezha XNU Debug"
#define QUD_GCC_BASE 0x00100000ULL
#define QUD_GCC_BYTES 0x40000u
#define QUD_DWC3_BASE 0x0a600000ULL
#define QUD_DWC3_BYTES 0x100000u
#define QUD_SMMU_BASE 0x15000000ULL
#define QUD_SMMU_BYTES 0x100000ULL
#define QUD_STREAM_ID 0x40u
/* N0 live.dtb: apps-smmu phandle6b SID40/mask0 has exactly one master,
 * ssusb/dwc3@a600000. This declaration ONLY permits an exact idle, exclusive
 * canonical route after DEVICE/run0/halt; all broad/shared/active states refuse.
 * qcom,handoff-smrs (display800/mask2) is not a blanket ownership grant. */
#define QUD_EXACT_USB_OWNER_SID 0x40u
#define QUD_DMA_IOVA 0x90000000ULL
#define QUD_GCC_CBCR_OFFSETS {0x39018u, 0x3902cu, 0x39028u, 0x39068u, 0x3906cu}
#define QUD_GCC_BCR_OFFSET 0x39000u
#define QUD_GCC_GDSCR_OFFSET 0x39004u
#define QUD_GCC_CFG_GDSCR_OFFSET 0x39008u
#define QUD_QSCRATCH_HS_PHY_CTRL_OFFSET 0xf8810u
#define QUD_QSCRATCH_VBUS_MASK ((1u << 20) | (1u << 28))
/* No module-owned SMC reset. The nezha board may qualify its existing
 * NezhaLog PE callback. The board selects normal shutdown or an explicitly
 * requested readonly-debug direct reset after one-use ACK-drained handoff. */
#define QUD_PSCI_SMC_RESET 0
#define QUD_EXISTING_PE_RESET_OWNER 1
#endif

/* SPDX-License-Identifier: MIT */
#ifndef QCOM_USB_STREAM_H
#define QCOM_USB_STREAM_H
#include <stdint.h>
#define QUD_STREAM_RECORDS 4u
enum qud_stream_reason {
 QUD_STREAM_UNOBSERVED, QUD_STREAM_EMPTY, QUD_STREAM_EXACT_IDLE,
 QUD_STREAM_MASKED, QUD_STREAM_MULTIPLE, QUD_STREAM_SHARED,
 QUD_STREAM_BANK_ACTIVE, QUD_STREAM_TYPE_UNKNOWN, QUD_STREAM_UNPROVEN,
 QUD_STREAM_CHANGED, QUD_STREAM_READ_FAILED
};
struct qud_stream_rule {
 uint32_t index, smr, s2cr, valid, sid, mask, low, high, type, cb;
 uint32_t cb_refs, nested_refs, cbar, sctlr, fsr, bank_read;
};
struct qud_stream_report {
 uint32_t version, reason, sid, matches, recorded, truncated, scanned, complete;
 uint32_t id0, id1, id2, cr0, cr2, gctl, dctl, dsts, halted, owner_policy;
 uint32_t handed_off, route_touched, retained, selected_cb;
 struct qud_stream_rule rules[QUD_STREAM_RECORDS];
};
const char *qcom_usb_stream_reason_name(uint32_t reason);
const char *qcom_usb_stream_domain_result_name(uint32_t result);
#endif

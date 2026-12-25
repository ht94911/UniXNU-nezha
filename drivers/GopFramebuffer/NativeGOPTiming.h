// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <stdint.h>

enum {NGP_TIMING_VERSION=1, NGP_TIMING_INTERFACES=2, NGP_TIMING_WORDS=26};
enum {NGP_TIMING_BEFORE_COPY=1, NGP_TIMING_AFTER_COPY=2};
enum {NGP_TIMING_OK=0, NGP_TIMING_ARGUMENT=1, NGP_TIMING_UNAVAILABLE=2,
      NGP_TIMING_IO=3, NGP_TIMING_CLOCK=4, NGP_TIMING_UNSTABLE=5};
enum {NGP_TIMING_READ_COMPLETE=1, NGP_TIMING_INTF0_STABLE=2, NGP_TIMING_INTF1_STABLE=4};
enum {NGP_TIMING_DIAGNOSTIC_WRITER_POSSIBLE=8};

// Raw display observations, not synthetic vsync events or presentation fences.
// The platform supplies the register definitions and their actual source profile.
struct NGPTimingRequest {uint64_t sequence;uint32_t phase,reserved;};
struct NGPTimingReply {
    uint32_t version,flags,hardware_version,attempts;
    uint64_t sequence,source_cookie;
    uint64_t cpu_before_us,cpu_after_us,counter_before,counter_after;
    uint32_t surface_handle,mapping,phase,status;
    uint32_t cpu_frames,gpu_fallbacks;
    uint32_t interfaces[NGP_TIMING_INTERFACES][NGP_TIMING_WORDS];
};
#if defined(__cplusplus)
static_assert(sizeof(NGPTimingRequest)==16 && sizeof(NGPTimingReply)==296,"GOP timing ABI");
#else
_Static_assert(sizeof(struct NGPTimingRequest)==16 && sizeof(struct NGPTimingReply)==296,"GOP timing ABI");
#endif

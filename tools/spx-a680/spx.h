// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
// Retained accelerator io_service_t owned by the caller. Offscreen probe only.
// 0: two pages verified; -1: null; -2: transport; -3: board/open; -4: probe.
int32_t nm_spx_a680_blit_probe(uint32_t accelerator_service);
#ifdef __cplusplus
}
#endif

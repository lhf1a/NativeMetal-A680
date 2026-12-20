// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <cstdint>
#include <cstring>
#include "pm4_a740/pm4_a740_cabi.h"

// The compiled A680 VS issues isam.base0.1d (u32) in units of 32-bit
// elements. An A740 FMT6_16_UINT descriptor indexes the wrong half-words.
// Restrict to the linear, dword-aligned input contract supported by this PSO.
static inline NmEmitStatus nm_spx_gen6_buffer(uint64_t address,uint64_t bytes,uint32_t *out){
    constexpr uint64_t start=1ull<<32, end=2ull<<32;
    if(!out || address<start || address>=end || !bytes || bytes>end-address ||
       bytes/4 >= (1u<<27))return NM_EMIT_ERR_INVALID_ARGUMENT;
    if((address|bytes)&3)return NM_EMIT_ERR_INVALID_ALIGNMENT;
    const uint64_t base=address&~63ull;
    std::memset(out,0,64);
    // FDL6 R32_UINT, linear/WZYX, X/Y/Z/ONE. No A7xx emulation metadata.
    out[0]=(0x4bu<<22)|(1u<<7)|(2u<<10)|(5u<<13);
    out[1]=uint32_t(bytes/4);
    out[2]=(4u<<29)|(1u<<4)|(uint32_t((address-base)/4)<<16);
    out[4]=uint32_t(base);
    out[5]=uint32_t(base>>32);
    return NM_EMIT_OK;
}

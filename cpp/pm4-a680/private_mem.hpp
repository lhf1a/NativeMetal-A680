// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <cstdint>

namespace spx680 {
// Mesa A680 (a6xx_gen2) has 4 SPs, each with 128*4*16 fibers.
// PVT_MEM_SIZE and STACK_OFFSET are per SP, not sizes of the backing BO.
constexpr uint32_t Fibers=8192, SPs=4, MaxPerFiber=4096;
constexpr uint32_t InstructionCache=64, MaxBlocks=8192, MaxConst=512;
struct Layout { uint32_t item=0, perSP=0; uint64_t bytes=0; };
constexpr bool layout(uint32_t raw, Layout &out) {
    out={};
    if(!raw)return true;
    if(raw>MaxPerFiber)return false;
    uint32_t v=512;
    while(v<raw)v*=2;
    out={v,v*Fibers,uint64_t(v)*Fibers*SPs};
    return true;
}
struct Scratch {
    uint64_t va=0;
    uint32_t item=0,perSP=0;
    bool wave=false;
    template<class Check>
    bool check(const Check &checkResource) const {
        if(!item)return !va&&!perSP&&!wave;
        Layout l;
        if(!layout(item,l)||l.item!=item||l.perSP!=perSP||!va||(va&4095))return false;
        return checkResource(va,l.bytes,4096,false)&&checkResource(va,l.bytes,4096,true);
    }
};
} // namespace spx680

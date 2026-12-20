// SPDX-License-Identifier: BSD-2-Clause-Patent
// CPU-only validator: independent packet decoding; no live GPU access.
#include "../../cpp/pm4-a680/sysmem.cpp"
#include <set>
int main(){
    Pipeline p{};
    p.vs_full=6;p.ps_full=1;p.vertex_id=0;p.color_id=0;p.vs_blocks=2;p.ps_blocks=1;
    auto &l=p.link;
    l.vs_out_count=2;l.pos_loc=4;l.stride_in_vpc=8;l.num_nonpos_var=4;
    l.psize_loc=l.primid_loc=l.viewid_loc=255;l.varmask[0]=15;
    l.vs_out_reg[0]=0x0f0d0f11;l.vs_vpc_dst[0]=0x400;l.vpc_interp_mode[0]=0x55;
    constexpr uint64_t code=0x100020000, target=0x100100000, done=0x1fffff000;
    uint32_t ib[1025]={};
    uint8_t page[4096]={};
    assert(constants(page,code));
    uint32_t packed[16]{};
    assert(nm_spx_gen6_buffer(code+4,24,packed)==NM_EMIT_OK);
    assert(packed[0]==0x12c0a880u && packed[1]==6 && packed[2]==0x80010010u);
    assert(!packed[7] && !packed[8] && !packed[11]);
    assert(nm_spx_gen6_buffer(code+2,24,packed)!=NM_EMIT_OK);
    assert(nm_spx_gen6_buffer(code,23,packed)!=NM_EMIT_OK);
    assert(nm_spx_gen6_buffer(0x1fffffffc,8,packed)!=NM_EMIT_OK);
    auto dw=[&](int off){uint32_t value;std::memcpy(&value,page+off,4);return value;};
    assert(dw(516)==6 && dw(580)==12);
    assert(dw(528)==0x20400 && dw(592)==0x20480);
    assert(!draw(p,code,target,done,ib,511));
    assert(!draw(p,target,target,done,ib,1024));
    assert(!draw(p,code,target,target+4096,ib,1024));
    assert(!draw(p,code,done,done-4096,ib,1024));
    assert(!draw(p,code+1,target,done,ib,1024));
    auto n=draw(p,code,target,done,ib,1024);
    assert(n>0 && n<=1024 && ib[1024]==0);
    unsigned draws=0,shaders=0,flushes=0;
    std::set<uint32_t> registers;
    for(size_t i=0;i<n;){
        const uint32_t h=ib[i++];
        auto count=(h>>28)==4 ? h&127:h&0x3fff;
        assert(count<=n-i);
        auto q=[&](int k){return (uint64_t(ib[i+k+1])<<32)|ib[i+k];};
        if((h>>28)==4) {
            assert((std::popcount(h&255)&1) && (std::popcount((h>>8)&0xfffff)&1));
            auto reg=(h>>8)&0x3ffff;
            assert(reg>=0x8000 && reg<=0xbbff);
            registers.insert(reg);
            if(count==2){
                switch(reg){
                    case 0x8825:assert(q(0)==target);break;
                    case 0xa81c:assert(q(0)==code);break;
                    case 0xa983:assert(q(0)==code+256);break;
                    case 0xab10:case 0xbb20:assert(q(0)==code+515);break;
                    default:assert(false);
                }
            }else assert(count==1);
        }else{
            assert((h>>28)==7 && (std::popcount(h&65535)&1) && (std::popcount((h>>16)&255)&1));
            const auto op=(h>>16)&127;
            switch(op) {
            case CP_LOAD_STATE6_GEOM:assert(count==3 && q(1)==code);++shaders;break;
            case CP_LOAD_STATE6_FRAG:assert(count==3 && q(1)==code+256);++shaders;break;
            case CP_DRAW_INDX_OFFSET:assert(count==3 && shaders==2 && ib[i+1]==1 && ib[i+2]==3);++draws;break;
            case CP_EVENT_WRITE:assert(count==4 && ib[i]==0x1d && q(1)==done && draws==1);++flushes;break;
            case CP_REG_WRITE:assert(count==3 && ib[i]==2 && ib[i+1]==0x8801);break;
            case CP_SET_DRAW_STATE:assert(count==3 && q(1)==0);break;
            case CP_SET_MARKER:case CP_SET_VISIBILITY_OVERRIDE:case CP_SKIP_IB2_ENABLE_GLOBAL:
            case CP_SKIP_IB2_ENABLE_LOCAL:assert(count==1);break;
            case CP_WAIT_FOR_IDLE:case CP_WAIT_FOR_ME:case CP_WAIT_MEM_WRITES:assert(!count);break;
            default:assert(false);
            }
        }
        i+=count;
    }
    for(uint32_t reg:{0x8825,0xa81c,0xa983,0xab10,0xbb20})assert(registers.count(reg));
    assert(draws==1 && shaders==2 && flushes==1);
    printf("Gen6 SYSMEM words=%zu registers=%zu preload=%u draws=%u flushes=%u PASS\n",n,registers.size(),shaders,draws,flushes);
}

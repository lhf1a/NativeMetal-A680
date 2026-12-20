// SPDX-License-Identifier: BSD-2-Clause-Patent
// Gen6 consumes only a validated NMCB with a matching single linear PSO.
// No real hardware, host pointers or mapped memory involved here.
#include "../../cpp/pm4-a680/sysmem.cpp"
#include <cassert>
#include <vector>
#include <memory>

struct TestWire {
    NmCommandBatchHeader h{};
    NmResourceDescriptor rs[5]{};
    NmCommandRecord c[16]{};
    struct {
        NmRenderPassBeginPayload rp{};
        NmRenderPipelinePayload pso{};
        NmRenderPipelineMrtExtPayload ex{};
        NmRenderPipelineLinkageExtPayload link{};
        NmRenderPipelineExt2Payload x{};
    } pd;
    NmVertexInputPayload vb{};
    NmFsPrefetchPayload pf{};
    NmViewportScissorPayload vp{};
};
int main(){
    TestWire w{};
    const uint64_t rt=0x100010000,vs=0x100080000,fs=0x1000a0000,desc=0x1000c0000;
    auto &h=w.h; h.magic=NM_COMMAND_BATCH_MAGIC;
    h.abi_major=NM_COMMAND_BATCH_ABI_MAJOR;h.abi_minor=NM_COMMAND_BATCH_ABI_MINOR;
    h.backend_kind=NM_BACKEND_XNU_ADRENO;h.header_bytes=sizeof(h);h.total_bytes=sizeof(w);
    h.address_space_generation=1;h.command_count=5;h.resource_count=4;
    h.resources_offset=offsetof(TestWire,rs);h.resources_bytes=4*sizeof(w.rs[0]);
    h.commands_offset=offsetof(TestWire,c);h.commands_bytes=h.command_count*sizeof(*w.c);
    h.payload_offset=offsetof(TestWire,pd);h.payload_bytes=sizeof(w.pd)+sizeof(w.vb)+sizeof(w.pf)+sizeof(w.vp);
    h.relocs_offset=h.fences_offset=h.total_bytes;
    uint64_t addresses[]={rt,vs,fs,desc};
    for(int i=0;i<4;i++){
        auto &r=w.rs[i];r.token.id=uint64_t(i)+1;r.gpu_addr.address_space_generation=1;
        r.gpu_addr.va=addresses[i];r.gpu_addr.size_bytes=i==0?Bytes:4096;
        r.layout=NM_LAYOUT_LINEAR;r.visibility.gpu_access_mask=i==0?3:1;
    }
    auto &rp=w.pd.rp;rp.color_count=1;rp.render_width=Width;rp.render_height=Height;rp.sample_count=1;
    auto &c=rp.colors[0];c.va=rt;c.size_bytes=Bytes;c.width=Width;c.height=Height;c.stride_bytes=Pitch;
    c.pixel_format=NM_FMT_BGRA8_UNORM;c.sample_count=1;c.load_action=NM_LOAD_ACTION_LOAD;c.store_action=NM_STORE_ACTION_STORE;
    auto &p=w.pd.pso;p.vs_va=vs;p.fs_va=fs;p.vs_instrlen=2;p.fs_instrlen=1;p.vs_full_regs=6;p.fs_full_regs=1;
    p.vpc_stride=8;p.pos_loc=4;p.psize_loc=255;p.num_nonpos_var=4;p.vs_out_count=2;
    p.vs_out_reg[0]=0x0f0d0f11;p.vs_vpc_dst[0]=0x400;p.sample_count=1;p.color_write_mask=15;p.mrt0_format=NM_FMT_BGRA8_UNORM;
    w.pd.link.vpc_interp_mode[0]=0x55;w.pd.link.varmask[0]=15;
    w.c[0].opcode=NM_CMD_BEGIN_PASS;w.c[0].payload_bytes=sizeof(rp);
    w.c[1].opcode=NM_CMD_BIND_RENDER_PIPELINE;w.c[1].payload_offset=sizeof(rp);w.c[1].payload_bytes=sizeof(w.pd)-sizeof(rp);
    w.c[2].opcode=NM_CMD_SET_GRAPHICS_BINDLESS;w.c[2].inline_args[1]=desc;
    w.c[3].opcode=NM_CMD_DRAW_PRIMITIVES;w.c[3].inline_args[0]=NM_PRIM_TRIANGLE_LIST;
    w.c[3].inline_args[1]=3ull<<32;w.c[3].inline_args[2]=1;
    w.c[4].opcode=NM_CMD_END_PASS;
    nm::pm4::IbLimits l{};l.chip_id=0x06080001;l.skip_reloc_tables=true;l.lrz_scratch_va=0x100130000;l.lrz_scratch_bytes=4096;
    nm::pm4::SegmentedBatch out;
    auto run=[&](){const auto *ptr=reinterpret_cast<const uint8_t*>(&w);
        auto st=nm_command_batch_validate_opts(ptr,sizeof(w),1,0);
        if(st!=NM_EMIT_OK)return st;
        return nm::pm4::emit_gen6(ptr,w.h,l,out);};
    // Synthetic 13-command compute CB with two dispatches. The GPR,
    // bindless mirror and preload words match the fixed SQ2 CS probe.
    {
        const auto saved=w;
        using R=nm::pm4::NmComputePipelineReflection;
        R refl{};
        refl.instrlen=1;refl.threadsize_mode=1;refl.flags=nm::pm4::NM_CS_REFLECT_BINDLESS_UAV;
        refl.local_id_regid=0;refl.wgid_constid=0xc0;
        refl.wgsize_constid=refl.wgoffset_constid=refl.linear_local_id_regid=0xfc;
        for(auto &record:w.c)record={};
        h.command_count=13;h.commands_bytes=13*sizeof(w.c[0]);
        auto *data=reinterpret_cast<uint8_t *>(&w)+h.payload_offset;
        uint32_t dp[16]={1,1,1,3,64,1,1,128,64,1,1,7};
        const uint32_t imm[16]={0x40000000u};
        static_assert(sizeof(w.pd)>=sizeof(R)+3*sizeof(dp));
        std::memcpy(data+sizeof(R),dp,sizeof(dp));
        std::memcpy(data+sizeof(R)+64,imm,sizeof(imm));
        dp[0]=2;dp[4]=128;
        std::memcpy(data+sizeof(R)+128,dp,sizeof(dp));
        auto &bind=w.c[0];
        bind.opcode=NM_CMD_BIND_COMPUTE_PIPELINE;bind.payload_bytes=sizeof(R);
        bind.inline_args[0]=vs;bind.inline_args[1]=8;bind.inline_args[2]=2;
        bind.resource_start=1;bind.resource_count=1;
        auto table=[&](unsigned ci,unsigned slot,uint64_t off){
            auto &op=w.c[ci];op.opcode=NM_CMD_SET_COMPUTE_BINDLESS;
            op.inline_args[0]=slot;op.inline_args[1]=desc+off;op.inline_args[2]=128;
            op.resource_start=3;op.resource_count=1;
        };
        table(1,0,0);table(2,2,256);table(3,3,512);
        auto constant=[&](unsigned ci,unsigned offset,unsigned src){
            auto &op=w.c[ci];op.opcode=NM_CMD_SET_GRAPHICS_CONSTANTS;
            op.inline_args[0]=5;op.inline_args[1]=offset;
            op.payload_offset=sizeof(R)+src;op.payload_bytes=64;
        };
        constant(4,0,0);constant(5,4,64);
        auto &ubo=w.c[6];ubo.opcode=NM_CMD_SET_SHADER_UBO;
        ubo.inline_args[0]=5;ubo.inline_args[1]=3;ubo.inline_args[2]=fs;ubo.inline_args[3]=64;
        ubo.resource_start=2;ubo.resource_count=1;
        auto &exec=w.c[7];exec.opcode=NM_CMD_DISPATCH_COMPUTE;
        exec.inline_args[0]=(1ull<<32)|1;exec.inline_args[1]=1;
        exec.inline_args[2]=(1ull<<32)|64;exec.inline_args[3]=1;
        w.c[8].opcode=NM_CMD_BARRIER;table(9,0,768);constant(10,0,128);
        w.c[11].opcode=NM_CMD_SET_SHADER_UBO;w.c[11].inline_args[0]=5;w.c[11].inline_args[1]=3;
        auto &second=w.c[12];second=exec;second.inline_args[0]=(1ull<<32)|2;
        auto submit=[&](){std::memcpy(data,&refl,sizeof(R));return run();};
        const int result=submit();
        printf("Gen6 direct CS commands=13 dispatches=2 rc=%d words=%zu segments=%zu\n",
               result,out.words.size(),out.segments.size());
        if(result!=NM_EMIT_OK)return 87;
        assert(out.segments.size()==1&&(out.segments[0].flags&NM_IB_SEG_CONTAINS_COMPUTE));
        assert(!(out.segments[0].flags&(NM_IB_SEG_CONTAINS_RENDER_PASS|NM_IB_SEG_CONTAINS_BLIT)));
        unsigned executions=0,flushes=0,configs=0,mirror=0,sets=0,preloads=0,params=0,ubos=0;
        for(size_t j=0;j<out.words.size();){
            const auto hdr=out.words[j++];
            assert((hdr>>28)==7||(hdr>>28)==4);
            unsigned n=(hdr>>28)==7 ? hdr&0x3fffu : hdr&127u;
            assert(n<=out.words.size()-j);
            const auto *v=out.words.data()+j;
            if(hdr==pm4_pkt4_hdr(0xa9b0,1)){assert(v[0]==0x80100100);++configs;}
            if(hdr==pm4_pkt4_hdr(0xb987,1))assert(v[0]==0x102);
            if(hdr==pm4_pkt4_hdr(0xb997,1))assert(v[0]==0x00fcfcc0);
            if(hdr==pm4_pkt4_hdr(0xb998,1))assert(v[0]==0x2fc);
            if(hdr==pm4_pkt4_hdr(0xb990,1))assert(v[0]==(3u|(63u<<2)));
            if(hdr==pm4_pkt4_hdr(0xb991,1))assert(v[0]==64u*(executions+1));
            if(hdr==pm4_pkt4_hdr(0xa9e8,2)||hdr==pm4_pkt4_hdr(0xb9c0,2)){
                assert(v[0]==(uint32_t(desc)+768u*executions+3u)&&v[1]==1);
                if(hdr==pm4_pkt4_hdr(0xb9c0,2))++mirror;else ++sets;
            }
            if(hdr==pm4_pkt7_hdr(CP_LOAD_STATE6_FRAG,3)){
                assert(v[0]==0x760000&&v[1]==uint32_t(vs)&&v[2]==1);++preloads;
            }
            if(hdr==pm4_pkt7_hdr(CP_LOAD_STATE6_FRAG,35)){
                assert(v[0]==0x2344000&&v[3]==executions+1&&v[11]==64&&v[19]==0x40000000u);
                ++params;
            }
            if(hdr==pm4_pkt7_hdr(CP_LOAD_STATE6_FRAG,5)){
                assert((v[0]&0x3fffu)==3);
                if(!executions)assert(v[3]==uint32_t(fs)&&v[4]==(1u|(4u<<17)));
                else assert(!v[3]&&!v[4]);
                ++ubos;
            }
            if(hdr==pm4_pkt7_hdr(CP_EXEC_CS,4)){
                assert(executions==flushes&&!v[0]&&v[1]==executions+1&&v[2]==1&&v[3]==1);
                ++executions;
            }
            if(hdr==pm4_pkt7_hdr(CP_EVENT_WRITE,4)&&v[0]==CACHE_FLUSH_TS){
                assert(v[1]==uint32_t(l.lrz_scratch_va)&&v[2]==1&&executions==flushes+1);
                ++flushes;
            }
            j+=n;
        }
        for(unsigned n:{executions,flushes,configs,sets,mirror,preloads,params,ubos})assert(n==2);
        auto bad=[&](){assert(submit()!=NM_EMIT_OK&&out.words.empty()&&out.segments.empty());};
        bind.resource_start=2;bad();bind.resource_start=1;
        bind.payload_bytes--;bad();bind.payload_bytes++;
        refl.instrlen=33;bad();refl.instrlen=1;
        refl.shared_size_bytes=32769;bad();refl.shared_size_bytes=0;
        refl.wgsize_constid=8;bad();refl.wgsize_constid=0xfc;
        w.c[1].inline_args[2]=0;bad();w.c[1].inline_args[2]=128;
        ubo.inline_args[2]=fs+4096-16;bad();ubo.inline_args[2]=fs;
        w.c[9].inline_args[1]=desc+4096-64;bad();w.c[9].inline_args[1]=desc+768;
        w.c[10].inline_args[1]=5;bad();w.c[10].inline_args[1]=0;
        second.inline_args[1]=1|(32ull<<32);bad();second.inline_args[1]=1;
        second.inline_args[3]=0;bad();second.inline_args[3]=1;
        second.opcode=NM_CMD_DISPATCH_COMPUTE_INDIRECT;bad();second.opcode=NM_CMD_DISPATCH_COMPUTE;
        h.resource_count=5;h.resources_bytes=sizeof(w.rs);
        w.rs[4]=w.rs[0];w.rs[4].token.id=5;
        w.rs[4].gpu_addr.va=refl.pvtmem_va=0x120000000ull;
        w.rs[4].gpu_addr.size_bytes=16777216;
        refl.pvtmem_size_per_item=512;refl.pvtmem_total_size=refl.pvtmem_stack_offset=4194304;
        refl.flags|=nm::pm4::NM_CS_REFLECT_PVT_PER_WAVE;
        assert(submit()==NM_EMIT_OK);
        w.rs[4].gpu_addr.size_bytes--;bad();w.rs[4].gpu_addr.size_bytes++;
        refl.pvtmem_stack_offset=0;bad();
        w=saved;
        puts("Gen6 compute: direct dispatch, constants, UBO unbind, UCHE, private scratch, 14 rejects PASS");
    }
    // Metal UI coverage and single-channel blur intermediates. Use the
    // physical tight pitch (not a BGRA-sized allocation), then break it.
    {
        const auto saved=w;
        int failed=0;
        struct Target { uint16_t fmt; a6xx_format hw; uint32_t bpp,mask; };
        for(auto x:std::array<Target,3>{{
            {NM_FMT_R8_UNORM,FMT6_8_UNORM,1,1},
            {NM_FMT_R16_FLOAT,FMT6_16_FLOAT,2,1},
            {NM_FMT_RG16_FLOAT,FMT6_16_16_FLOAT,4,3}}}){
            w=saved;
            c.pixel_format=p.mrt0_format=x.fmt;
            c.load_action=NM_LOAD_ACTION_CLEAR;
            c.clear_value[0]=std::bit_cast<uint32_t>(0.5f);
            c.clear_value[1]=std::bit_cast<uint32_t>(-0.25f);
            c.stride_bytes=Width*x.bpp;
            c.size_bytes=w.rs[0].gpu_addr.size_bytes=c.stride_bytes*Height;
            const int rc=run();
            printf("narrow fmt=%u pitch=%u rc=%d words=%zu segments=%zu\n",
                   x.fmt,c.stride_bytes,rc,out.words.size(),out.segments.size());
            if(rc!=NM_EMIT_OK){
                assert(out.words.empty()&&out.segments.empty());++failed;continue;
            }
            assert(out.segments.size()==1);
            bool clear=false,mrt=false,control=false,draw=false;
            for(size_t j=0;j<out.words.size();){
                auto hdr=out.words[j++];
                unsigned n=(hdr>>28)==7?hdr&0x3fff:hdr&127;
                assert(n<=out.words.size()-j);
                if(hdr==pm4_pkt4_hdr(REG_A6XX_RB_A2D_CLEAR_COLOR_DW0,4)){
                    assert(out.words[j]==(x.bpp==1?128u:0x3800u));
                    if(x.mask==3)assert(out.words[j+1]==0xb400u);
                    clear=true;
                }
                auto buf=RB_MRT_BUF_INFO(A6XX,0,.color_format=x.hw,.color_tile_mode=TILE6_LINEAR,.color_swap=WZYX);
                if(hdr==pm4_pkt4_hdr(buf.reg,1)&&out.words[j]==lo(buf.value))mrt=true;
                auto ctrl=A6XX_RB_MRT_CONTROL(0,.component_enable=x.mask);
                if(hdr==pm4_pkt4_hdr(ctrl.reg,1)&&out.words[j]==lo(ctrl.value))control=true;
                if(hdr==pm4_pkt7_hdr(CP_DRAW_INDX_OFFSET,3))draw=clear&&mrt&&control;
                j+=n;
            }
            assert(draw);
            --c.size_bytes;assert(run()!=NM_EMIT_OK&&out.words.empty());++c.size_bytes;
            c.stride_bytes-=64;assert(run()!=NM_EMIT_OK&&out.words.empty());
            c.stride_bytes+=64;c.layout=NM_LAYOUT_UBWC_4;
            assert(run()!=NM_EMIT_OK&&out.words.empty()&&out.segments.empty());
        }
        w=saved;
        if(failed)return 83;
        puts("Gen6 narrow RT clear + draw, 9 invalid extents/layouts rejected PASS");
    }
    // WindowServer batch topology, not a pixel replay. Keep the same BO
    // leases and vary the number of passes and draws independently.
    {
        struct LargeWire {
            NmCommandBatchHeader header;
            NmResourceDescriptor resources[5];
            NmCommandRecord cmds[16385];
            decltype(w.pd) data;
        };
        auto large=[&](unsigned np,unsigned nd,unsigned nc,unsigned budget,unsigned fault){
            auto z=std::make_unique<LargeWire>();
            auto &lh=z->header;lh=w.h;z->data=w.pd;
            std::copy_n(w.rs,5,z->resources);
            lh.total_bytes=sizeof(*z);
            lh.resources_offset=offsetof(LargeWire,resources);
            lh.commands_offset=offsetof(LargeWire,cmds);
            lh.payload_offset=offsetof(LargeWire,data);
            lh.payload_bytes=sizeof(z->data);
            lh.relocs_offset=lh.fences_offset=lh.total_bytes;
            lh.command_count=nc;lh.commands_bytes=nc*sizeof(w.c[0]);
            unsigned pos=0;
            assert(np && nd>=np && nc>=2*np+3*nd && nc<=16385);
            for(unsigned pass=0;pass<np;++pass){
                z->cmds[pos++]=w.c[0];
                const unsigned end=(pass+1)*nd/np;
                for(unsigned draw=pass*nd/np;draw<end;++draw){
                    z->cmds[pos++]=w.c[1];
                    z->cmds[pos++]=w.c[2];
                    z->cmds[pos++]=w.c[3];
                }
                z->cmds[pos++]=w.c[4];
            }
            // Remaining wire slots are NOP, not invented client data.
            assert(pos<=nc);
            if(fault==1)z->cmds[pos-1]=w.c[0]; // nested begin
            if(fault==2)z->cmds[0].payload_bytes=sizeof(w.pd.rp)-1;
            if(fault==3)z->cmds[pos-1]={}; // missing end
            if(fault==4)z->cmds[pos-2].inline_args[2]=0; // late invalid instance count
            if(fault==5){z->cmds[0]={};z->cmds[0].opcode=NM_CMD_BIND_COMPUTE_PIPELINE;}
            const auto *ptr=reinterpret_cast<const uint8_t *>(z.get());
            auto lim=l;lim.max_dwords_per_ib=budget;
            assert(nm_command_batch_validate_opts(ptr,sizeof(*z),1,0)==NM_EMIT_OK);
            auto status=nm::pm4::emit_gen6(ptr,lh,lim,out);
            printf("passes=%u draws=%u commands=%u cap=%u fault=%u rc=%d words=%zu segments=%zu\n",
                   np,nd,nc,budget,fault,int(status),out.words.size(),out.segments.size());
            if(status!=NM_EMIT_OK){
                assert(out.words.empty()&&out.segments.empty());
                return int(status);
            }
            assert(out.words.size()<=budget&&out.words.size()<=1000000&&out.segments.size()==1);
            assert(out.segments[0].word_count==out.words.size());
            unsigned drawPackets=0;
            for(size_t j=0;j<out.words.size();){
                uint32_t op=out.words[j++];
                assert((op>>28)==7||(op>>28)==4);
                unsigned n=(op>>28)==7 ? op&0x3fffu : op&127u;
                assert(n<=out.words.size()-j);
                if(op==pm4_pkt7_hdr(CP_DRAW_INDX_OFFSET,3))++drawPackets;
                j+=n;
            }
            assert(drawPackets==nd);
            return int(status);
        };
        constexpr unsigned desktop=1000000;
        int failed=0;
        for(const auto &v : std::vector<std::array<unsigned,3>>{
             {32,32,160},{33,33,165},{1,256,770},{1,257,773},
             {43,214,1532},{56,283,1926},{86,322,2320},{42,208,1391},
             {131,452,3060}}){
            failed+=large(v[0],v[1],v[2],desktop,0)!=NM_EMIT_OK;
        }
        assert(large(32,32,160,1024,0)==NM_EMIT_ERR_OUT_OF_CAPACITY);
        assert(large(1,500,1502,desktop,0)==NM_EMIT_OK);
        assert(large(1,600,1802,desktop,0)==NM_EMIT_OK);
        assert(large(1,1,16384,desktop,0)==NM_EMIT_OK);
        assert(large(1,1,16385,desktop,0)==NM_EMIT_ERR_UNSUPPORTED_FEATURE);
        for(unsigned f=1;f<=5;++f)assert(large(2,2,10,desktop,f)==NM_EMIT_ERR_UNSUPPORTED_FEATURE);
        if(failed)return 79;
        puts("Gen6 pass and draw budgets; late failure atomicity PASS");
    }
    // Reproduce the direct UBO release used by the Metal planner. Draw
    // twice in one pass: an omitted binding must not alias a previous slot.
    {
        auto saved=w;
        auto &e=w.pd.x;
        p.color_write_mask=7;
        p.vs_constlen_vec4s=8;e.vs_driver_param_offset_vec4=4;e.vs_driver_param_dwords=3;
        auto &vp=w.vp;
        vp.width=Width+8;vp.height=Height;vp.origin_x=-4;vp.zfar=1;vp.viewport_count=1;
        vp.scissor_w=0;vp.scissor_h=0;
        w.c[8]=w.c[4];w.c[4]=w.c[3];w.c[7]=w.c[3];
        w.c[7].inline_args[1]|=5;w.c[7].inline_args[2]|=uint64_t(3)<<32;
        w.c[3]={};w.c[3].opcode=NM_CMD_SET_SHADER_UBO;w.c[3].inline_args[0]=4;
        w.c[3].inline_args[1]=3;w.c[3].inline_args[2]=desc+512;w.c[3].inline_args[3]=64;
        w.c[5]=w.c[3];w.c[5].inline_args[2]=w.c[5].inline_args[3]=0;
        w.c[6].opcode=NM_CMD_SET_VIEWPORT_SCISSOR;
        w.c[6].payload_offset=offsetof(TestWire,vp)-offsetof(TestWire,pd);
        w.c[6].payload_bytes=sizeof(vp);
        h.command_count=9;h.commands_bytes=9*sizeof(w.c[0]);
        const int status=run();
        printf("composite UBO release + clipped draw rc=%d words=%zu segments=%zu\n",status,out.words.size(),out.segments.size());
        if(status!=NM_EMIT_OK)return 78;
        unsigned ubos=0,params=0,draws=0;
        uint32_t tl=0,br=0,mask=0;
        for(size_t j=0;j<out.words.size();){
            auto hdr=out.words[j++];
            unsigned n=(hdr>>28)==7 ? hdr&0x3fff : hdr&127;
            assert(n<=out.words.size()-j);
            if(hdr==pm4_pkt7_hdr(CP_LOAD_STATE6_FRAG,5)){
                assert((out.words[j]&0x3fff)==3);
                if(!ubos)assert(out.words[j+3]&&out.words[j+4]);
                else assert(!out.words[j+3]&&!out.words[j+4]);
                ++ubos;
            }
            if(hdr==pm4_pkt7_hdr(CP_LOAD_STATE6_GEOM,7)){
                assert((out.words[j]&0x3fff)==4);
                assert(out.words[j+4]==(params?5u:0u)&&out.words[j+5]==(params?3u:0u));++params;
            }
            if(hdr==pm4_pkt4_hdr(GRAS_SC_SCREEN_SCISSOR_TL(A6XX,0).reg,1))tl=out.words[j];
            if(hdr==pm4_pkt4_hdr(GRAS_SC_SCREEN_SCISSOR_BR(A6XX,0).reg,1))br=out.words[j];
            if(hdr==pm4_pkt4_hdr(REG_A6XX_RB_PS_OUTPUT_MASK,1))mask=out.words[j];
            if(hdr==pm4_pkt7_hdr(CP_DRAW_INDX_OFFSET,3)){
                assert(mask==15);
                if(draws++)assert(tl==0x10001&&br==0);
            }
            j+=n;
        }
        assert(ubos==2&&params==2&&draws==2);
        e.vs_driver_param_offset_vec4=8;assert(run()!=NM_EMIT_OK&&out.words.empty());
        e.vs_driver_param_offset_vec4=4;
        w.c[5].inline_args[2]=desc;assert(run()!=NM_EMIT_OK&&out.words.empty());
        w.c[5].inline_args[2]=0;w.c[5].inline_args[3]=64;
        assert(run()!=NM_EMIT_OK&&out.words.empty());
        w.c[5].inline_args[3]=0;vp.scissor_w=Width;vp.scissor_h=Height;
        vp.origin_x=Width+1;assert(run()==NM_EMIT_OK);
        w=saved;
        puts("Gen6 direct state: bound -> zero UBO, clipped viewport, per-draw driver constants PASS");
    }
    auto ok=run();if(ok!=NM_EMIT_OK)std::fprintf(stderr,"positive control status=%d\n",int(ok));
    // 494 base + 15 Round 3 words (poly offset 6, point minmax/size 4, blend const 5).
    assert(ok==NM_EMIT_OK&&out.words.size()==509&&out.segments.size()==1);
    auto reject=[&](){assert(run()!=NM_EMIT_OK);assert(out.words.empty() && out.segments.empty());};
    // Standalone Stencil8 as used by the Metal notification compositor.
    // Reuse the vertex payload area as storage for two fixed-function
    // state changes. No device pointers or real GPU accesses are used.
    {
        const auto saved=w;
        auto &z=rp.depth_stencil;
        rp.has_depth_stencil=1;rp.stencil_clear_value=0x37;
        rp.render_width=31;rp.render_height=29;
        z.pixel_format=NM_FMT_STENCIL8;z.layout=NM_LAYOUT_TILED_6_3;
        z.width=127;z.height=61;z.stride_bytes=128;
        z.array_pitch_bytes=8192;z.size_bytes=8192;z.va=0x100200000;z.sample_count=1;
        auto flags=[](unsigned action){
            return NM_ATT_FLAG_HAS_STENCIL_ACTIONS|(action<<NM_ATT_FLAG_STENCIL_LOAD_SHIFT)|
                   (NM_STORE_ACTION_STORE<<NM_ATT_FLAG_STENCIL_STORE_SHIFT);
        };
        z.flags=flags(NM_LOAD_ACTION_CLEAR);
        auto &r=w.rs[4];r=w.rs[0];r.token.id=5;r.layout=z.layout;r.pixel_format=z.pixel_format;
        r.width=z.width;r.height=z.height;r.stride_bytes=z.stride_bytes;
        r.gpu_addr.va=z.va;r.gpu_addr.size_bytes=z.size_bytes;
        h.resource_count=5;h.resources_bytes=sizeof(w.rs);
        w.pd.link.fs_stencilref_regid=Invalid;p.front_facing_cw=1;
        NmDepthStencilPayload ds{};
        ds.stencil_enable=1;ds.stencil_ref=0xb43c;ds.stencil_read_write_mask=0x3ca50ff0;
        ds.stencil_front_word=(1u<<16)|NM_COMPARE_ALWAYS|(2u<<8);
        ds.stencil_back_word=0;
        auto state=[&](unsigned i,const NmDepthStencilPayload &v){
            const unsigned off=(i==3?0:sizeof(v));
            static_assert(sizeof(w.vb)>=2*sizeof(v));
            auto *dst=reinterpret_cast<uint8_t*>(&w.vb);
            std::memcpy(dst+off,&v,sizeof(v));
            auto &cmd=w.c[i];cmd={};cmd.opcode=NM_CMD_SET_DEPTH_STENCIL_STATE;
            cmd.payload_offset=uint32_t(offsetof(TestWire,vb)-offsetof(TestWire,pd))+off;
            cmd.payload_bytes=sizeof(v);
        };
        w.c[7]=w.c[4];w.c[4]=w.c[6]=w.c[3];state(3,ds);
        auto read=ds;read.stencil_front_word=(1u<<16)|NM_COMPARE_EQUAL;
        read.stencil_back_word=(1u<<16)|NM_COMPARE_NOT_EQUAL|(1u<<4)|(3u<<8)|(4u<<12);
        state(5,read);h.command_count=8;h.commands_bytes=8*sizeof(w.c[0]);
        const auto rc=run();
        std::printf("Standalone S8 clear, replace, compare rc=%d words=%zu segments=%zu\n",
                    int(rc),out.words.size(),out.segments.size());
        if(rc!=NM_EMIT_OK)return 82;
        unsigned clears=0,drawsS8=0;bool enabled=false,bound=false,cw=false;
        uint32_t ctl=0,ref=0,rm=0,wm=0,depthCtl=0,late=0;
        for(size_t j=0;j<out.words.size();){
            const uint32_t op=out.words[j++];
            const unsigned n=(op>>28)==7?op&0x3fffu:op&127u;
            assert(n<=out.words.size()-j);
            auto reg=[&](unsigned r){return op==pm4_pkt4_hdr(r,1);};
            if(op==pm4_pkt4_hdr(REG_A6XX_RB_A2D_CLEAR_COLOR_DW0,4)){
                assert(out.words[j]==0x37 && !out.words[j+1] && !out.words[j+2] && !out.words[j+3]);++clears;
            }
            if(reg(RB_STENCIL_BUFFER_INFO(A6XX).reg))bound=out.words[j]==1;
            if(reg(GRAS_SU_STENCIL_CNTL(A6XX).reg))enabled=out.words[j]==1;
            if(reg(GRAS_SU_CNTL(A6XX).reg))cw=out.words[j]==lo(GRAS_SU_CNTL(A6XX,.front_cw=true,.linehalfwidth=0.5f).value);
            if(reg(REG_A6XX_RB_STENCIL_CNTL))ctl=out.words[j];
            if(reg(REG_A6XX_RB_STENCIL_REF_CNTL))ref=out.words[j];
            if(reg(REG_A6XX_RB_STENCIL_MASK))rm=out.words[j];
            if(reg(REG_A6XX_RB_STENCIL_WRITE_MASK))wm=out.words[j];
            if(reg(REG_A6XX_RB_DEPTH_CNTL))depthCtl=out.words[j];
            if(reg(REG_A6XX_RB_DEPTH_PLANE_CNTL))late=out.words[j];
            if(op==pm4_pkt7_hdr(CP_DRAW_INDX_OFFSET,3)){
                assert(enabled&&bound&&cw&&depthCtl==0);
                assert(late==lo(A6XX_RB_DEPTH_PLANE_CNTL(.z_mode=A6XX_LATE_Z).value));
                assert(rm==0x0ff0&&ref==0xb43c&&(ctl&7)==7);
                if(!drawsS8)assert(wm==0xa5&&((ctl>>8)&7)==7&&((ctl>>14)&7)==2&&
                                   (ctl>>20)==7);
                else assert(wm==0x3ca5&&((ctl>>8)&7)==2&&((ctl>>20)&7)==5&&
                            ((ctl>>23)&7)==1&&((ctl>>26)&7)==3&&((ctl>>29)&7)==4);
                ++drawsS8;
            }
            j+=n;
        }
        assert(drawsS8==2&&clears==1&&!enabled&&!bound&&!ctl);
        z.flags=flags(NM_LOAD_ACTION_LOAD);assert(run()==NM_EMIT_OK);
        assert(std::count(out.words.begin(),out.words.end(),pm4_pkt7_hdr(CP_BLIT,1))==0);
        z.flags=flags(NM_LOAD_ACTION_CLEAR)|NM_ATT_FLAG_HAS_SEPARATE_STENCIL;reject();
        z.flags=flags(3);reject();z.flags=flags(NM_LOAD_ACTION_CLEAR);
        z.layout=NM_LAYOUT_UBWC_4;reject();z.layout=NM_LAYOUT_TILED_6_3;
        z.stride_bytes=127;reject();z.stride_bytes=128;
        z.array_pitch_bytes=4096;reject();z.array_pitch_bytes=8192;
        --z.size_bytes;reject();++z.size_bytes;
        --r.gpu_addr.size_bytes;reject();++r.gpu_addr.size_bytes;
        r.visibility.gpu_access_mask=1;reject();r.visibility.gpu_access_mask=3;
        z.sample_count=2;reject();z.sample_count=1;
        const auto va=z.va;z.va=r.gpu_addr.va=c.va;reject();z.va=r.gpu_addr.va=va;
        ds.stencil_front_word|=0x8;state(3,ds);reject();ds.stencil_front_word&=~0x8u;state(3,ds);
        w.pd.link.fs_stencilref_regid=0;reject();w.pd.link.fs_stencilref_regid=Invalid;
        w.c[1]=w.c[7];h.command_count=2;h.commands_bytes=2*sizeof(w.c[0]);
        assert(run()==NM_EMIT_OK&&std::count(out.words.begin(),out.words.end(),pm4_pkt7_hdr(CP_BLIT,1))==1);
        w=saved;
        puts("Gen6 S8: two face controls + independent masks, nil back, LOAD/CLEAR, 12 rejects PASS");
    }
    // 1,315 is a real large shader size, not a limit: only 64 blocks
    // should be preloaded. FS and VS addresses must remain independent.
    {
        spx680::Layout mem{};
        assert(spx680::layout(1,mem)&&mem.item==512&&mem.perSP==4194304&&mem.bytes==16777216);
        assert(spx680::layout(513,mem)&&mem.item==1024&&mem.bytes==33554432);
        assert(spx680::layout(4096,mem)&&mem.bytes==134217728);
        assert(!spx680::layout(4097,mem)&&!spx680::layout(UINT32_MAX,mem));
        auto &e=w.pd.x;
        h.resource_count=5;h.resources_bytes=sizeof(w.rs);
        auto &lease=w.rs[4];lease=w.rs[0];lease.token.id=5;
        lease.gpu_addr.va=e.fs_pvtmem_va=0x120000000ull;
        lease.gpu_addr.size_bytes=16777216;
        e.fs_pvtmem_size_per_item=512;e.fs_pvtmem_total_size=4194304;
        e.ext2_flags=NM_EXT2_FLAG_FS_PVT_PER_WAVE;
        p.fs_instrlen=1315;p.fs_constlen_vec4s=408;
        w.rs[2].gpu_addr.size_bytes=1315*128;
        w.pd.link.flags=NM_LINK_FLAG_FS_HAS_KILL;
        assert(run()==NM_EMIT_OK);
        auto reg=[&](uint32_t r,unsigned n=1){
            auto h=pm4_pkt4_hdr(r,n);
            auto i=std::find(out.words.begin(),out.words.end(),h);
            assert(i!=out.words.end()&&size_t(out.words.end()-i)>n);
            return i+1;
        };
        assert(*reg(REG_A6XX_SP_PS_INSTR_SIZE)==1315);
        assert(*reg(REG_A6XX_SP_PS_PVT_MEM_PARAM)==1);
        assert(*reg(REG_A6XX_SP_PS_PVT_MEM_SIZE)==(1024u|0x80000000u));
        assert(*reg(REG_A6XX_SP_PS_PVT_MEM_STACK_OFFSET)==2048);
        assert(*reg(REG_A6XX_SP_PS_PVT_MEM_BASE,2)==0x20000000);
        assert(reg(REG_A6XX_SP_PS_PVT_MEM_BASE,2)[1]==1);
        assert(*reg(REG_A6XX_RB_DEPTH_PLANE_CNTL)==A6XX_LATE_Z);
        auto load=CP_LOAD_STATE6_0(.state_type=ST6_SHADER,.state_src=SS6_INDIRECT,
              .state_block=SB6_FS_SHADER,.num_unit=64);
        assert(std::count(out.words.begin(),out.words.end(),lo(load.value))==1);
        lease.gpu_addr.size_bytes--;reject();lease.gpu_addr.size_bytes++;
        lease.visibility.gpu_access_mask=1;reject();lease.visibility.gpu_access_mask=3;
        e.fs_pvtmem_va++;reject();e.fs_pvtmem_va--;
        e.fs_pvtmem_total_size/=2;reject();e.fs_pvtmem_total_size*=2;
        e.fs_pvtmem_size_per_item=1024;reject();e.fs_pvtmem_size_per_item=512;
        p.vs_constlen_vec4s=105;reject();p.vs_constlen_vec4s=0;
        p.fs_instrlen=1316;reject();p.fs_instrlen=1;
        e={};e.ext2_flags=NM_EXT2_FLAG_VS_PVT_PER_WAVE;reject();e={};
        e.vs_pvtmem_va=lease.gpu_addr.va;e.vs_pvtmem_size_per_item=512;e.vs_pvtmem_total_size=4194304;
        assert(run()==NM_EMIT_OK&&*reg(REG_A6XX_SP_VS_PVT_MEM_PARAM)==1);
        assert(*reg(REG_A6XX_SP_VS_PVT_MEM_SIZE)==1024);
        e={};w.pd.link.flags=0;p.fs_constlen_vec4s=0;
        w.rs[2].gpu_addr.size_bytes=4096;
        h.resource_count=4;h.resources_bytes=4*sizeof(w.rs[0]);lease={};
        puts("Gen6 PVT: VS, FS, per-wave, 1315 blocks / 64 preload, discard, 8 rejects PASS");
    }
    // Match the textured CA transition: a VFD-backed quad followed
    // by a vertex-ID shader (no new SET_VERTEX_BUFFERS) with PSIZE.
    {
        auto save=w;
        auto &vb=w.vb;
        vb.binding_count=1;vb.attr_count=3;
        vb.bindings[0]={desc,256,32,0};
        for(unsigned j=0;j<3;j++) vb.attrs[j]={0,j*8,NM_VTX_FMT_FLOAT2,0x304+j*4};
        w.c[7]=w.c[4];
        w.c[6]=w.c[3];w.c[5]=w.c[1];w.c[4]=w.c[3];
        w.c[3]={};w.c[3].opcode=NM_CMD_SET_VERTEX_BUFFERS;
        w.c[3].payload_bytes=sizeof(vb);w.c[3].payload_offset=offsetof(TestWire,vb)-offsetof(TestWire,pd);
        h.command_count=8;h.commands_bytes=8*sizeof(w.c[0]);
        p.vpc_stride=27;p.pos_loc=22;p.psize_loc=26;p.num_nonpos_var=22;
        p.vs_out_count=3;p.vs_out_reg[1]=0x0119;p.vs_vpc_dst[0]=(26u<<16)|(22u<<8);
        w.pd.x.ext2_flags=NM_EXT2_FLAG_HAS_PSIZE;
        assert(run()==NM_EMIT_OK);
        uint32_t cnt=0,last=~0u,pc=0,loc=0;
        unsigned drawn=0;
        for(size_t j=0;j<out.words.size();){
            uint32_t word=out.words[j++];
            unsigned n=(word>>28)==7?word&0x3fff:word&127;
            assert(n<=out.words.size()-j);
            if(word==pm4_pkt4_hdr(REG_A6XX_VFD_CNTL_0,1))cnt=out.words[j];
            if(word==pm4_pkt4_hdr(PC_VS_CNTL(A6XX).reg,1))pc=out.words[j];
            if(word==pm4_pkt4_hdr(VPC_VS_CNTL(A6XX).reg,1))loc=(out.words[j]>>16)&255;
            if(word==pm4_pkt7_hdr(CP_DRAW_INDX_OFFSET,3)){
                ++drawn;
                fprintf(stderr,"PSO transition draw=%u fetch=0x%x PC_VS=0x%x psizeLoc=%u\n",drawn,cnt,pc,loc);
                if(drawn==1)assert(cnt);else last=cnt;
            }
            j+=n;
        }
        if(drawn!=2||last!=0||!(pc&A6XX_PC_VS_CNTL_PSIZE)||loc!=26)return 77;
        p.psize_loc=27;reject();p.psize_loc=24;reject();p.psize_loc=255;reject();
        w=save;
        puts("Gen6: reset VFD at bind, PSIZE PC/VPC agreement + 3 rejects PASS");
    }
    // Blits used by the direct UBO staging path precede BEGIN_PASS.
    {
        auto save=w;
        w.c[0]={};w.c[0].opcode=NM_CMD_BLIT_COPY_BUFFER;
        h.command_count=1;h.commands_bytes=sizeof(w.c[0]);
        auto a=w.c[0].inline_args;
        a[0]=desc;a[1]=rt;a[2]=128;a[3]=3;a[4]=0;
        assert(run()==NM_EMIT_OK);
        a[2]=130;reject();a[2]=128;
        a[3]=1;reject();a[3]=3;
        a[0]=desc+4096-64;reject();a[0]=desc;
        w.c[0].opcode=NM_CMD_BLIT_COPY_TEXTURE;
        a[2]=8ull|(4ull<<32);a[3]=64ull|(128ull<<32);
        a[4]=NM_FMT_BGRA8_UNORM|(uint64_t(NM_FMT_BGRA8_UNORM)<<16);
        assert(run()==NM_EMIT_OK&&std::count(out.words.begin(),out.words.end(),pm4_pkt7_hdr(CP_MEMCPY,5))==4);
        a[4]|=1ull<<32;reject();a[4]&=UINT32_MAX;
        a[4]^=1ull<<16;reject();a[4]^=1ull<<16;
        a[3]=16ull|(128ull<<32);reject();
        w=save;
        puts("Gen6 pre-pass UBO staging, pitched texture, 6 rejects PASS");
    }
    // SkyLight SimpleTextureFragment: a bindless prefetch precedes the
    // textured quad. Check Gen6 packing, not the distinct A7xx bit layout.
    {
        auto save=w;
        auto &pf=w.pf;
        pf.count=1;
        auto &q=pf.cmds[0];
        q.samp_id=1;q.tex_id=1;q.samp_bindless_id=0;q.tex_bindless_id=1;
        q.dst=4;q.wrmask=15;q.bindless=1;q.cmd=1;
        p.vs_instrlen=1;p.fs_instrlen=1;p.vs_full_regs=5;p.fs_full_regs=2;
        p.vpc_stride=6;p.pos_loc=2;p.num_nonpos_var=2;p.vs_vpc_dst[0]=0x200;
        w.pd.link.varmask[0]=3;
        for(auto &reg:w.pd.link.fs_ij_regid)reg=252;
        w.pd.link.fs_ij_regid[0]=0;
        w.c[7]=w.c[4];w.c[4]=w.c[3];w.c[5]=w.c[1];w.c[6]=w.c[3];
        w.c[3]={};w.c[3].opcode=NM_CMD_SET_FS_PREFETCH;
        w.c[3].payload_bytes=sizeof(pf);w.c[3].payload_offset=offsetof(TestWire,pf)-offsetof(TestWire,pd);
        w.c[2].inline_args[0]=1;w.c[2].inline_args[2]=128;
        h.command_count=8;h.commands_bytes=8*sizeof(w.c[0]);
        const int sky=run();
        printf("SkyLight prefetch rc=%d words=%zu segments=%zu\n",sky,out.words.size(),out.segments.size());
        if(sky!=NM_EMIT_OK)return 78;
        // Expect preload exactly once and then an explicit reset on bind.
        unsigned loads=0,resets=0,indices=0;
        for(size_t j=0;j<out.words.size();){
            uint32_t word=out.words[j++];
            unsigned n=(word>>28)==7?word&0x3fff:word&127;
            assert(n<=out.words.size()-j);
            if(word==pm4_pkt4_hdr(REG_A6XX_SP_PS_INITIAL_TEX_LOAD_CNTL,2)){
                assert((out.words[j]&7)==1);
                assert(out.words[j+1]==((1u<<7)|(1u<<11)|(4u<<16)|(15u<<22)|(1u<<28)|(1u<<29)));
                loads++;
            }
            if(word==pm4_pkt4_hdr(REG_A6XX_SP_PS_INITIAL_TEX_INDEX_CMD(0),1)){
                assert(out.words[j]==65536);indices++;
            }
            if(word==pm4_pkt4_hdr(REG_A6XX_SP_PS_INITIAL_TEX_LOAD_CNTL,1)){
                assert((out.words[j]&7)==0);resets++;
            }
            j+=n;
        }
        assert(loads==1&&indices==1&&resets==1);
        pf.count=5;reject();pf.count=1;
        q.tex_id=32;reject();q.tex_id=1;
        q.samp_id=16;reject();q.samp_id=1;
        q.bindless=0;reject();q.bindless=1;
        q.wrmask=0;reject();q.wrmask=15;
        q.tex_bindless_id=64;reject();q.tex_bindless_id=1;
        q.tex_bindless_id=2;reject();q.tex_bindless_id=1; // beyond the slice, inside its shared BO
        q.samp_bindless_id=2;reject();q.samp_bindless_id=0;
        q.tex_id=2;reject();q.tex_id=1;
        q.samp_id=0;reject();q.samp_id=1;
        w.c[2].inline_args[0]=0;reject();w.c[2].inline_args[0]=1;
        q.cmd=7;reject();q.cmd=1;
        c.load_action=NM_LOAD_ACTION_CLEAR;
        c.clear_value[0]=0x3f000000u;
        for(unsigned fmt:{NM_FMT_RGBA8_UNORM_SRGB,NM_FMT_BGRA8_UNORM_SRGB,NM_FMT_RGBA16_FLOAT,
                          NM_FMT_RGB10A2_UNORM,NM_FMT_BGR10A2_UNORM}){
            c.pixel_format=p.mrt0_format=fmt;
            bool f16=fmt==NM_FMT_RGBA16_FLOAT;
            bool srgb=fmt==NM_FMT_RGBA8_UNORM_SRGB||fmt==NM_FMT_BGRA8_UNORM_SRGB;
            bool bgr=fmt==NM_FMT_BGRA8_UNORM_SRGB||fmt==NM_FMT_BGR10A2_UNORM;
            c.stride_bytes=f16?Pitch*2:Pitch;
            c.size_bytes=w.rs[0].gpu_addr.size_bytes=c.stride_bytes*Height;
            assert(run()==NM_EMIT_OK);
            auto i=std::find(out.words.begin(),out.words.end(),pm4_pkt4_hdr(REG_A6XX_RB_A2D_CLEAR_COLOR_DW0,4));
            assert(i!=out.words.end()&&i[bgr?3:1]==(srgb?188u:0x3800u));
            auto g=std::find(out.words.begin(),out.words.end(),pm4_pkt4_hdr(REG_A6XX_RB_SRGB_CNTL,1));
            assert(g!=out.words.end()&&bool(g[1]&1)==srgb);
            if(f16){c.stride_bytes=Pitch;reject();c.stride_bytes=Pitch*2;}
        }
        puts("Gen6 prefetch+reset, 5 color formats, 13 rejects PASS");
        w=save;
    }
    c.layout=NM_LAYOUT_UBWC_4;reject();c.layout=NM_LAYOUT_LINEAR;
    p.blend_enable=1;p.src_rgb_factor=NM_BLEND_SRC1_ALPHA;reject();
    p.src_rgb_factor=NM_BLEND_SRC_ALPHA;p.dst_rgb_factor=NM_BLEND_ONE_MINUS_SRC_ALPHA;p.dst_alpha_factor=NM_BLEND_ONE;
    assert(run()==NM_EMIT_OK);
    p.blend_enable=0;
    w.c[3].opcode=NM_CMD_DRAW_INDEXED_PRIMITIVES;reject();w.c[3].opcode=NM_CMD_DRAW_PRIMITIVES;
    w.rs[0].visibility.gpu_access_mask=1;reject();w.rs[0].visibility.gpu_access_mask=3;
    w.rs[3].gpu_addr.size_bytes=127;reject();w.rs[3].gpu_addr.size_bytes=4096;
    w.c[1].inline_args[2]=desc;reject();w.c[1].inline_args[2]=0;
    rp.render_mode=NM_RENDER_MODE_GMEM;reject();rp.render_mode=NM_RENDER_MODE_SYSMEM;
    w.rs[0].gpu_addr.address_space_generation=2;reject();w.rs[0].gpu_addr.address_space_generation=1;
    assert(run()==NM_EMIT_OK);
    auto resize=[&](unsigned n){h.command_count=n;h.commands_bytes=n*sizeof(*w.c);};
    w.c[5]=w.c[4];w.c[4]=w.c[3];resize(6);
    assert(run()==NM_EMIT_OK && out.words.size()>900 && out.segments.size()==1);
    auto draws=[&](){return std::count(out.words.begin(),out.words.end(),pm4_pkt7_hdr(CP_DRAW_INDX_OFFSET,3));};
    assert(draws()==2);
    l.max_dwords_per_ib=512;
    // Overflowing the IB budget must report OUT_OF_CAPACITY, never UNSUPPORTED_FEATURE.
    assert(run()==NM_EMIT_ERR_OUT_OF_CAPACITY&&out.words.empty()&&out.segments.empty());
    l.max_dwords_per_ib=16384;
    for(int i=0;i<6;++i)w.c[6+i]=w.c[i];
    resize(12);assert(run()==NM_EMIT_OK && draws()==4);
    c.load_action=NM_LOAD_ACTION_CLEAR;
    assert(run()==NM_EMIT_OK && std::count(out.words.begin(),out.words.end(),pm4_pkt7_hdr(CP_BLIT,1))==2);
    c.width=rp.render_width=128; c.height=rp.render_height=64;c.stride_bytes=512;
    assert(run()==NM_EMIT_OK && draws()==4);
    c.stride_bytes=508;reject();c.stride_bytes=512;
    w.c[9].inline_args[1]=1ull<<32;reject();w.c[9]=w.c[3];
    w.c[10].opcode=NM_CMD_SET_GRAPHICS_BINDLESS;
    w.c[10].inline_args[0]=1;w.c[10].inline_args[1]=desc;w.c[10].inline_args[2]=64;
    w.c[11]=w.c[3];w.c[12]=w.c[5];resize(13);
    assert(run()==NM_EMIT_OK && draws()==4);
    w.c[10].inline_args[0]=5;reject();
    w.c[10].inline_args[0]=1;w.c[10].inline_args[1]=desc+4096;reject();
    w.c[10].inline_args[1]=desc;
    p.fs_flags=1u<<8;
    assert(run()==NM_EMIT_OK&&draws()==4);
    unsigned feedback=0;
    for(size_t j=0;j<out.words.size();){
        uint32_t word=out.words[j++];
        unsigned n=(word>>28)==7 ? word&0x3fff : word&127;
        assert(n<=out.words.size()-j);
        if(word==pm4_pkt7_hdr(CP_MEM_WRITE,18)){
            assert(out.words[j]==0x130040 && out.words[j+1]==1);
            feedback++;
        }
        j+=n;
    }
    assert(feedback==4);
    w.rs[0].visibility.gpu_access_mask=2;reject();w.rs[0].visibility.gpu_access_mask=3;
    p.fs_flags=2u<<8;reject();p.fs_flags=0;
    p.blend_enable=1;
    for(unsigned op=0;op<=4;op++) {
        p.alpha_blend_op=p.rgb_blend_op=op;
        assert(run()==NM_EMIT_OK);
    }
    p.alpha_blend_op=5;reject();
    p.alpha_blend_op=0;resize(6);
    auto &z=rp.depth_stencil;rp.has_depth_stencil=1;
    z.pixel_format=NM_FMT_DEPTH32_FLOAT;z.layout=NM_LAYOUT_TILED_6_3;
    z.load_action=NM_LOAD_ACTION_CLEAR;z.store_action=NM_STORE_ACTION_STORE;
    z.clear_value[0]=0x3f800000;z.stride_bytes=512;z.width=128;z.height=64;
    z.size_bytes=32768;z.va=0x100200000;z.sample_count=1;
    w.rs[4]=w.rs[0];w.rs[4].token.id=5;w.rs[4].gpu_addr.va=z.va;
    w.rs[4].layout=NM_LAYOUT_TILED_6_3;w.rs[4].gpu_addr.size_bytes=z.size_bytes;
    h.resource_count=5;h.resources_bytes=sizeof(w.rs);
    rp.render_width=31;rp.render_height=29;
    assert(run()==NM_EMIT_OK && draws()==2);
    assert(std::count(out.words.begin(),out.words.end(),pm4_pkt7_hdr(CP_BLIT,1))==2);
    z.size_bytes--;reject();z.size_bytes++;
    z.va++;reject();z.va--;
    z.layout=NM_LAYOUT_LINEAR;reject();z.layout=NM_LAYOUT_TILED_6_3;
    z.pixel_format=NM_FMT_DEPTH32_FLOAT_STENCIL8;reject();z.pixel_format=NM_FMT_DEPTH32_FLOAT;
    assert(run()==NM_EMIT_OK);
    auto &idx=w.c[3];
    idx.opcode=NM_CMD_DRAW_INDEXED_PRIMITIVES;idx.inline_args[0]=desc+512;
    idx.inline_args[1]=NM_PRIM_TRIANGLE_LIST;
    idx.inline_args[2]=(1ull<<32)|6;idx.inline_args[3]=0;idx.inline_args[4]=12;
    assert(run()==NM_EMIT_OK);
    assert(std::count(out.words.begin(),out.words.end(),pm4_pkt7_hdr(CP_DRAW_INDX_OFFSET,7))==1);
    idx.inline_args[4]=10;reject();idx.inline_args[4]=12;
    idx.inline_args[0]++;reject();idx.inline_args[0]--;
    NmVertexInputPayload vi{};
    vi.binding_count=1;vi.attr_count=1;
    vi.bindings[0]={desc,128,16,0};
    vi.attrs[0]={0,4,NM_VTX_FMT_FLOAT2,0x304};
    uint32_t scratch[128]{};Stream stream{scratch,128};
    auto valid=[&](uint64_t va,uint64_t len,uint32_t){return va==desc && len<=128;};
    assert(vertex_input(stream,vi,valid)==nullptr);
    vi.attrs[0].buffer_index=1;
    assert(vertex_input(stream,vi,valid)!=nullptr);
    vi.attrs[0].buffer_index=0;vi.bindings[0].size_bytes=256;
    assert(vertex_input(stream,vi,valid)!=nullptr);
    // Gen6 2-MRT + S8 + 0-MRT stencil-only + multi-MRT fb_fetch + FRAG_FACE.
    {
        const auto saved=w;
        struct MrtWire {
            NmCommandBatchHeader h{};
            NmResourceDescriptor rs[6]{};
            NmCommandRecord c[10]{};
            struct {
                NmRenderPassBeginPayload rp{};
                NmRenderPipelinePayload pso{};
                NmRenderPipelineMrtExtPayload ex{};
                NmRenderPipelineLinkageExtPayload link{};
                NmRenderPipelineExt2Payload x{};
            } pd;
            NmRenderPipelinePayload pso2{};
            NmRenderPipelineMrtExtPayload ex2{};
            NmRenderPipelineLinkageExtPayload link2{};
        } mw{};
        const uint64_t rt0=0x100010000,rt1=0x100050000,s8va=0x100200000;
        mw.h.magic=NM_COMMAND_BATCH_MAGIC;
        mw.h.abi_major=NM_COMMAND_BATCH_ABI_MAJOR;mw.h.abi_minor=NM_COMMAND_BATCH_ABI_MINOR;
        mw.h.backend_kind=NM_BACKEND_XNU_ADRENO;mw.h.header_bytes=sizeof(mw.h);mw.h.total_bytes=sizeof(mw);
        mw.h.address_space_generation=1;mw.h.command_count=7;mw.h.resource_count=6;
        mw.h.resources_offset=offsetof(MrtWire,rs);mw.h.resources_bytes=sizeof(mw.rs);
        mw.h.commands_offset=offsetof(MrtWire,c);mw.h.commands_bytes=mw.h.command_count*sizeof(mw.c[0]);
        mw.h.payload_offset=offsetof(MrtWire,pd);mw.h.payload_bytes=sizeof(mw)-offsetof(MrtWire,pd);
        mw.h.relocs_offset=mw.h.fences_offset=mw.h.total_bytes;
        for(int i=0;i<4;++i)mw.rs[i]=w.rs[i];
        mw.rs[0].gpu_addr.va=rt0;mw.rs[0].gpu_addr.size_bytes=256*1024;
        mw.rs[4]=mw.rs[0];mw.rs[4].token.id=5;mw.rs[4].gpu_addr.va=rt1;mw.rs[4].gpu_addr.size_bytes=64*1024;
        mw.rs[5]=mw.rs[0];mw.rs[5].token.id=6;mw.rs[5].gpu_addr.va=s8va;mw.rs[5].gpu_addr.size_bytes=16384;
        mw.rs[5].layout=NM_LAYOUT_TILED_6_3;mw.rs[5].pixel_format=NM_FMT_STENCIL8;
        mw.rs[5].width=128;mw.rs[5].height=64;mw.rs[5].stride_bytes=128;
        auto &mrp=mw.pd.rp;mrp=rp;mrp.color_count=2;mrp.render_width=64;mrp.render_height=64;mrp.has_depth_stencil=1;
        mrp.colors[0].va=rt0;mrp.colors[0].pixel_format=NM_FMT_RGBA16_FLOAT;mrp.colors[0].width=64;mrp.colors[0].height=64;
        mrp.colors[0].stride_bytes=512;mrp.colors[0].size_bytes=512*64;mrp.colors[0].load_action=NM_LOAD_ACTION_CLEAR;
        mrp.colors[1]=mrp.colors[0];mrp.colors[1].va=rt1;mrp.colors[1].pixel_format=NM_FMT_R16_FLOAT;
        mrp.colors[1].stride_bytes=128;mrp.colors[1].size_bytes=128*64;
        auto &mz=mrp.depth_stencil;mz={};mz.pixel_format=NM_FMT_STENCIL8;mz.layout=NM_LAYOUT_TILED_6_3;
        mz.width=128;mz.height=64;mz.stride_bytes=128;mz.array_pitch_bytes=8192;mz.size_bytes=8192;mz.va=s8va;mz.sample_count=1;
        mz.flags=NM_ATT_FLAG_HAS_STENCIL_ACTIONS|(NM_LOAD_ACTION_CLEAR<<NM_ATT_FLAG_STENCIL_LOAD_SHIFT)|
                 (NM_STORE_ACTION_STORE<<NM_ATT_FLAG_STENCIL_STORE_SHIFT);
        mw.pd.pso=p;mw.pd.pso.mrt0_format=NM_FMT_RGBA16_FLOAT;mw.pd.pso.fs_flags=3u<<8;
        mw.pd.ex.mrt_count=2;mw.pd.ex.fs_depth_regid=Invalid;mw.pd.ex.fs_smask_regid=Invalid;
        mw.pd.ex.mrts[0]={NM_FMT_RGBA16_FLOAT,15,1,NM_BLEND_SRC_ALPHA,NM_BLEND_ONE_MINUS_SRC_ALPHA,NM_BLEND_OP_ADD,
                          NM_BLEND_ONE,NM_BLEND_ONE_MINUS_SRC_ALPHA,NM_BLEND_OP_ADD,0,1,0};
        mw.pd.ex.mrts[1]={NM_FMT_R16_FLOAT,1,0,NM_BLEND_ONE,NM_BLEND_ZERO,NM_BLEND_OP_ADD,
                          NM_BLEND_ONE,NM_BLEND_ZERO,NM_BLEND_OP_ADD,4,0,0};
        mw.pd.link=w.pd.link;mw.pd.link.fs_stencilref_regid=Invalid;
        mw.pd.link.flags|=NM_LINK_FLAG_FRAG_FACE;mw.pd.link.fs_face_regid=8;
        mw.pso2=p;mw.pso2.mrt0_format=NM_FMT_RGBA16_FLOAT;mw.pso2.ps_output_regid=Invalid;mw.pso2.fs_flags=0;
        mw.ex2.mrt_count=2;mw.ex2.fs_depth_regid=Invalid;mw.ex2.fs_smask_regid=Invalid;
        mw.ex2.mrts[0]={NM_FMT_RGBA16_FLOAT,0,0,NM_BLEND_ONE,NM_BLEND_ZERO,NM_BLEND_OP_ADD,NM_BLEND_ONE,NM_BLEND_ZERO,NM_BLEND_OP_ADD,Invalid,0,0};
        mw.ex2.mrts[1]={NM_FMT_R16_FLOAT,0,0,NM_BLEND_ONE,NM_BLEND_ZERO,NM_BLEND_OP_ADD,NM_BLEND_ONE,NM_BLEND_ZERO,NM_BLEND_OP_ADD,Invalid,0,0};
        mw.link2=w.pd.link;mw.link2.fs_stencilref_regid=Invalid;
        mw.c[0].opcode=NM_CMD_BEGIN_PASS;mw.c[0].payload_bytes=sizeof(mrp);
        mw.c[1].opcode=NM_CMD_BIND_RENDER_PIPELINE;mw.c[1].payload_offset=sizeof(mrp);mw.c[1].payload_bytes=sizeof(mw.pd)-sizeof(mrp);
        mw.c[2].opcode=NM_CMD_SET_GRAPHICS_BINDLESS;mw.c[2].inline_args[1]=desc;
        mw.c[3]={};mw.c[3].opcode=NM_CMD_DRAW_PRIMITIVES;mw.c[3].inline_args[0]=NM_PRIM_TRIANGLE_LIST;
        mw.c[3].inline_args[1]=3ull<<32;mw.c[3].inline_args[2]=1;
        mw.c[4].opcode=NM_CMD_BIND_RENDER_PIPELINE;mw.c[4].payload_offset=offsetof(MrtWire,pso2)-offsetof(MrtWire,pd);
        mw.c[4].payload_bytes=sizeof(mw.pso2)+sizeof(mw.ex2)+sizeof(mw.link2);
        mw.c[5]=mw.c[3];
        mw.c[6].opcode=NM_CMD_END_PASS;
        auto mrun=[&](){const auto *ptr=reinterpret_cast<const uint8_t*>(&mw);
            auto st=nm_command_batch_validate_opts(ptr,sizeof(mw),1,0);
            if(st!=NM_EMIT_OK)return st;
            return nm::pm4::emit_gen6(ptr,mw.h,l,out);};
        assert(mrun()==NM_EMIT_OK);
        unsigned drawIdx=0,tsize2=0,fb2=0,faceProg=0,faceIn=0,srgbSeen=0;
        uint32_t lastRbMrt=0,lastSpMrt=0,lastSpMask=0,lastRbMask=0,lastSpBlend=0,lastRbBlend=0;
        for(size_t j=0;j<out.words.size();){
            const auto op=out.words[j++];
            const unsigned n=(op>>28)==7?op&0x3fffu:op&127u;
            assert(n<=out.words.size()-j);
            const auto *v=out.words.data()+j;
            if(op==pm4_pkt4_hdr(REG_A6XX_RB_PS_MRT_CNTL,1))lastRbMrt=v[0];
            if(op==pm4_pkt4_hdr(REG_A6XX_SP_PS_MRT_CNTL,1))lastSpMrt=v[0];
            if(op==pm4_pkt4_hdr(REG_A6XX_SP_PS_OUTPUT_MASK,1))lastSpMask=v[0];
            if(op==pm4_pkt4_hdr(REG_A6XX_RB_PS_OUTPUT_MASK,1))lastRbMask=v[0];
            if(op==pm4_pkt4_hdr(REG_A6XX_SP_BLEND_CNTL,1))lastSpBlend=v[0];
            if(op==pm4_pkt4_hdr(REG_A6XX_RB_BLEND_CNTL,1))lastRbBlend=v[0];
            if(op==pm4_pkt4_hdr(REG_A6XX_SP_PS_TSIZE,1)&&v[0]==2)++tsize2;
            if(op==pm4_pkt7_hdr(CP_MEM_WRITE,34))++fb2;
            if(op==pm4_pkt4_hdr(SP_REG_PROG_ID_0(A6XX).reg,1)&&(v[0]&0xffu)==8u)++faceProg;
            if(op==pm4_pkt4_hdr(REG_A6XX_RB_PS_INPUT_CNTL,1)&&(v[0]&A6XX_RB_PS_INPUT_CNTL_FACENESS))++faceIn;
            if(op==pm4_pkt4_hdr(REG_A6XX_RB_SRGB_CNTL,1))srgbSeen=v[0];
            if(op==pm4_pkt7_hdr(CP_DRAW_INDX_OFFSET,3)){
                if(drawIdx==0){
                    assert(lastRbMrt==2&&lastSpMrt==2&&lastSpMask==0xffu&&lastRbMask==0xffu);
                    assert((lastSpBlend&0x1ffu)==(1u|A6XX_SP_BLEND_CNTL_INDEPENDENT_BLEND_EN));
                    assert((lastRbBlend&0x1ffu)==(1u|A6XX_RB_BLEND_CNTL_INDEPENDENT_BLEND));
                }else{
                    assert(lastRbMrt==2&&lastSpMrt==2&&lastSpMask==0u&&lastRbMask==0u);
                }
                ++drawIdx;
            }
            j+=n;
        }
        std::printf("MRT check: drawIdx=%u tsize2=%u fb2=%u faceProg=%u faceIn=%u srgb=%u\n",
                    drawIdx,tsize2,fb2,faceProg,faceIn,srgbSeen);
        assert(drawIdx==2&&tsize2==1&&fb2==1&&faceProg==1&&faceIn==1&&srgbSeen==0);
        // sRGB MRT0 variant.
        mrp.colors[0].pixel_format=mw.pd.pso.mrt0_format=mw.pd.ex.mrts[0].pixel_format=
            mw.pso2.mrt0_format=mw.ex2.mrts[0].pixel_format=NM_FMT_BGRA8_UNORM_SRGB;
        assert(mrun()==NM_EMIT_OK);
        bool foundSrgb=false;
        for(size_t j=0;j+1<out.words.size();++j)
            if(out.words[j]==pm4_pkt4_hdr(REG_A6XX_RB_SRGB_CNTL,1)&&(out.words[j+1]&1u))foundSrgb=true;
        assert(foundSrgb);
        mrp.colors[0].pixel_format=mw.pd.pso.mrt0_format=mw.pd.ex.mrts[0].pixel_format=
            mw.pso2.mrt0_format=mw.ex2.mrts[0].pixel_format=NM_FMT_RGBA16_FLOAT;
        // 6 negative MRT rejection checks.
        auto mrej=[&](){assert(mrun()!=NM_EMIT_OK&&out.words.empty()&&out.segments.empty());};
        mrp.color_count=5;mrej();mrp.color_count=2;
        mrp.colors[1].va=rt0;mrej();mrp.colors[1].va=rt1;
        mw.pd.ex.mrts[1].pixel_format=NM_FMT_BGRA8_UNORM;mrej();mw.pd.ex.mrts[1].pixel_format=NM_FMT_R16_FLOAT;
        mw.pd.ex.mrts[1].blend_enable=1;mw.pd.ex.mrts[1].src_rgb_factor=NM_BLEND_SRC1_ALPHA;mrej();
        mw.pd.ex.mrts[1].blend_enable=0;mw.pd.ex.mrts[1].src_rgb_factor=NM_BLEND_ONE;
        mw.pd.pso.fs_flags=1u<<10;mrej();mw.pd.pso.fs_flags=3u<<8;
        mz.va=mw.rs[5].gpu_addr.va=rt1;mrej();mz.va=mw.rs[5].gpu_addr.va=s8va;
        w=saved;
        puts("Gen6 MRT: 2-MRT + S8 + 0-MRT stencil-only + fb_fetch=2 + FRAG_FACE + sRGB + 6 rejects PASS");
    }
    // Gen6 linear non-RT op=23 (TEXTURE_TO_BUFFER) copy formats.
    {
        const auto saved=w;
        struct CopyWire {
            NmCommandBatchHeader h{};
            NmResourceDescriptor rs[2]{};
            NmCommandRecord c[1]{};
            NmBufferTextureCopyPayload cp{};
        } cw{};
        const uint64_t tva=0x100010000,bva=0x100050000;
        cw.h.magic=NM_COMMAND_BATCH_MAGIC;
        cw.h.abi_major=NM_COMMAND_BATCH_ABI_MAJOR;cw.h.abi_minor=NM_COMMAND_BATCH_ABI_MINOR;
        cw.h.backend_kind=NM_BACKEND_XNU_ADRENO;cw.h.header_bytes=sizeof(cw.h);cw.h.total_bytes=sizeof(cw);
        cw.h.address_space_generation=1;cw.h.command_count=1;cw.h.resource_count=2;
        cw.h.resources_offset=offsetof(CopyWire,rs);cw.h.resources_bytes=sizeof(cw.rs);
        cw.h.commands_offset=offsetof(CopyWire,c);cw.h.commands_bytes=sizeof(cw.c);
        cw.h.payload_offset=offsetof(CopyWire,cp);cw.h.payload_bytes=sizeof(cw.cp);
        cw.h.relocs_offset=cw.h.fences_offset=cw.h.total_bytes;
        cw.rs[0]=w.rs[0];cw.rs[0].token.id=1;cw.rs[0].gpu_addr.va=tva;cw.rs[0].gpu_addr.size_bytes=65536;cw.rs[0].visibility.gpu_access_mask=1;
        cw.rs[1]=w.rs[0];cw.rs[1].token.id=2;cw.rs[1].gpu_addr.va=bva;cw.rs[1].gpu_addr.size_bytes=65536;cw.rs[1].visibility.gpu_access_mask=2;
        cw.c[0].opcode=NM_CMD_BLIT_COPY_TEXTURE_TO_BUFFER;cw.c[0].payload_bytes=sizeof(cw.cp);
        auto crun=[&](){const auto *ptr=reinterpret_cast<const uint8_t*>(&cw);
            auto st=nm_command_batch_validate_opts(ptr,sizeof(cw),1,0);
            if(st!=NM_EMIT_OK)return st;
            return nm::pm4::emit_gen6(ptr,cw.h,l,out);};
        auto &cp=cw.cp;
        cp.buf_va=bva;cp.tex_va=tva;cp.tex_size_bytes=65536;
        cp.tex_width=64;cp.tex_height=16;cp.copy_width=64;cp.copy_height=1;
        cp.buf_bytes_per_row=0;cp.tex_bytes_per_row=256;cp.pixel_format=NM_FMT_R32_UINT;cp.tex_layout=NM_LAYOUT_LINEAR;
        assert(crun()==NM_EMIT_OK&&std::count(out.words.begin(),out.words.end(),pm4_pkt7_hdr(CP_MEMCPY,5))==1);
        cp.pixel_format=NM_FMT_RGBA32_FLOAT;cp.tex_bytes_per_row=1024;cp.buf_bytes_per_row=1024;cp.copy_height=4;
        assert(crun()==NM_EMIT_OK&&std::count(out.words.begin(),out.words.end(),pm4_pkt7_hdr(CP_MEMCPY,5))==1);
        cp.pixel_format=NM_FMT_BC1_RGBA;assert(crun()!=NM_EMIT_OK&&out.words.empty());
        cp.pixel_format=NM_FMT_RGBA32_FLOAT;cp.tex_layout=NM_LAYOUT_TILED_6_3;assert(crun()!=NM_EMIT_OK&&out.words.empty());
        cp.tex_layout=NM_LAYOUT_LINEAR;cp.tex_bytes_per_row=512;assert(crun()!=NM_EMIT_OK&&out.words.empty());
        w=saved;
        puts("Gen6 linear op=23: R32_UINT 1-row(bpr=0), RGBA32_FLOAT multi-row, 3 rejects PASS");
    }
    // Round 3: 0-color D16/D32F/S8, D32F_S8, separate stencil, dual-src, blend color,
    // cull/depth-bias/clip-clamp/wireframe/clip-distance/point/line, extra color formats,
    // bindless sets 2..3, FS_WRITES_DEPTH, FILL_BUFFER, CLEAR_TEXTURE, WAIT/SIGNAL_FENCE.
    {
        const auto saved=w;
        // 1. 0-color depth-only (D16, D32F), stencil-only (S8), combined D32F_S8, separate stencil.
        struct DsWire {
            NmCommandBatchHeader h{};
            NmResourceDescriptor rs[5]{};
            NmCommandRecord c[6]{};
            struct {
                NmRenderPassBeginPayload rp{};
                NmRenderPassAttachmentDesc sep{};
                NmRenderPipelinePayload pso{};
                NmRenderPipelineMrtExtPayload ex{};
                NmRenderPipelineLinkageExtPayload link{};
                NmDepthStencilPayload ds{};
            } pd;
        } dw{};
        const uint64_t dva=0x100200000,sva=0x100300000;
        dw.h.magic=NM_COMMAND_BATCH_MAGIC;
        dw.h.abi_major=NM_COMMAND_BATCH_ABI_MAJOR;dw.h.abi_minor=NM_COMMAND_BATCH_ABI_MINOR;
        dw.h.backend_kind=NM_BACKEND_XNU_ADRENO;dw.h.header_bytes=sizeof(dw.h);dw.h.total_bytes=sizeof(dw);
        dw.h.address_space_generation=1;dw.h.command_count=5;dw.h.resource_count=5;
        dw.h.resources_offset=offsetof(DsWire,rs);dw.h.resources_bytes=sizeof(dw.rs);
        dw.h.commands_offset=offsetof(DsWire,c);dw.h.commands_bytes=5*sizeof(dw.c[0]);
        dw.h.payload_offset=offsetof(DsWire,pd);dw.h.payload_bytes=sizeof(dw.pd);
        dw.h.relocs_offset=dw.h.fences_offset=dw.h.total_bytes;
        for(int i=0;i<4;++i)dw.rs[i]=w.rs[i];
        dw.rs[0].gpu_addr.va=dva;dw.rs[0].gpu_addr.size_bytes=65536;
        dw.rs[0].layout=NM_LAYOUT_TILED_6_3;dw.rs[0].pixel_format=NM_FMT_DEPTH32_FLOAT;
        dw.rs[4]=dw.rs[0];dw.rs[4].token.id=5;dw.rs[4].gpu_addr.va=sva;dw.rs[4].gpu_addr.size_bytes=16384;
        dw.rs[4].pixel_format=NM_FMT_STENCIL8;dw.rs[4].width=128;dw.rs[4].height=64;dw.rs[4].stride_bytes=128;
        dw.pd.rp.color_count=0;dw.pd.rp.render_width=64;dw.pd.rp.render_height=64;dw.pd.rp.sample_count=1;
        dw.pd.rp.render_mode=NM_RENDER_MODE_SYSMEM;dw.pd.rp.has_depth_stencil=1;
        auto &dz=dw.pd.rp.depth_stencil;
        dz.va=dva;dz.size_bytes=32768;dz.width=128;dz.height=64;dz.stride_bytes=512;
        dz.pixel_format=NM_FMT_DEPTH32_FLOAT;dz.layout=NM_LAYOUT_TILED_6_3;
        dz.load_action=NM_LOAD_ACTION_CLEAR;dz.store_action=NM_STORE_ACTION_STORE;dz.sample_count=1;
        dz.clear_value[0]=0x3f800000u;
        dw.pd.pso=p;dw.pd.pso.mrt0_format=NM_FMT_NONE;dw.pd.pso.ps_output_regid=Invalid;
        dw.pd.ex.mrt_count=0;dw.pd.ex.fs_depth_regid=Invalid;dw.pd.ex.fs_smask_regid=Invalid;
        dw.pd.link=w.pd.link;dw.pd.link.fs_stencilref_regid=Invalid;
        dw.pd.ds.depth_test_enable=1;dw.pd.ds.depth_write_enable=1;dw.pd.ds.depth_compare_func=NM_COMPARE_LESS;
        dw.c[0].opcode=NM_CMD_BEGIN_PASS;dw.c[0].payload_bytes=sizeof(dw.pd.rp);
        dw.c[1].opcode=NM_CMD_BIND_RENDER_PIPELINE;
        dw.c[1].payload_offset=uint32_t(offsetof(DsWire,pd.pso)-offsetof(DsWire,pd));
        dw.c[1].payload_bytes=sizeof(dw.pd.pso)+sizeof(dw.pd.ex)+sizeof(dw.pd.link);
        dw.c[2].opcode=NM_CMD_SET_DEPTH_STENCIL_STATE;
        dw.c[2].payload_offset=uint32_t(offsetof(DsWire,pd.ds)-offsetof(DsWire,pd));
        dw.c[2].payload_bytes=sizeof(dw.pd.ds);
        dw.c[3].opcode=NM_CMD_DRAW_PRIMITIVES;dw.c[3].inline_args[0]=NM_PRIM_TRIANGLE_LIST;
        dw.c[3].inline_args[1]=3ull<<32;dw.c[3].inline_args[2]=1;
        dw.c[4].opcode=NM_CMD_END_PASS;
        auto drun=[&](){const auto *ptr=reinterpret_cast<const uint8_t*>(&dw);
            auto st=nm_command_batch_validate_opts(ptr,sizeof(dw),1,0);
            if(st!=NM_EMIT_OK)return st;
            return nm::pm4::emit_gen6(ptr,dw.h,l,out);};
        assert(drun()==NM_EMIT_OK);
        {
            unsigned evColor=0,evDepth=0;
            for(size_t j=0;j+1<out.words.size();++j)
                if(out.words[j]==pm4_pkt7_hdr(CP_EVENT_WRITE,4)){
                    if(out.words[j+1]==0x1du)++evColor;
                    if(out.words[j+1]==0x1cu)++evDepth;
                }
            // 1 A2D clear flush (0x1d) + 1 depth flush (0x1c), no RT color flush at END_PASS.
            assert(evColor==1 && evDepth==1);
        }
        // D16 0-color depth-only.
        dz.pixel_format=NM_FMT_DEPTH16_UNORM;dz.stride_bytes=256;dz.size_bytes=16384;
        assert(drun()==NM_EMIT_OK);
        // S8 0-color stencil-only.
        dz.pixel_format=NM_FMT_STENCIL8;dz.va=sva;dz.stride_bytes=128;dz.array_pitch_bytes=8192;dz.size_bytes=8192;
        dz.flags=NM_ATT_FLAG_HAS_STENCIL_ACTIONS|(NM_LOAD_ACTION_CLEAR<<NM_ATT_FLAG_STENCIL_LOAD_SHIFT)|
                 (NM_STORE_ACTION_STORE<<NM_ATT_FLAG_STENCIL_STORE_SHIFT);
        dw.pd.ds.stencil_enable=1;dw.pd.ds.stencil_front_word=(1u<<16)|NM_COMPARE_ALWAYS;
        assert(drun()==NM_EMIT_OK);
        // Combined D32F_S8 (valid 40960B).
        dz.va=dva;dz.pixel_format=NM_FMT_DEPTH32_FLOAT_STENCIL8;dz.stride_bytes=512;dz.array_pitch_bytes=0;
        dz.size_bytes=40960;
        assert(drun()==NM_EMIT_OK);
        bool sawDbase=false,sawSbase=false,sawUnbind=false;
        for(size_t j=0;j+2<out.words.size();++j){
            if(out.words[j]==pm4_pkt4_hdr(REG_A6XX_RB_DEPTH_BUFFER_BASE,2)&&out.words[j+1]==lo(dva))sawDbase=true;
            if(out.words[j]==pm4_pkt4_hdr(REG_A6XX_RB_STENCIL_BUFFER_BASE,2)&&out.words[j+1]==lo(dva+32768))sawSbase=true;
            if(out.words[j]==pm4_pkt4_hdr(REG_A6XX_RB_STENCIL_BUFFER_BASE,2)&&out.words[j+1]==0)sawUnbind=true;
        }
        assert(sawDbase&&sawSbase&&sawUnbind);
        // D32F_S8 too small (32768B) must reject.
        dz.size_bytes=32768;assert(drun()!=NM_EMIT_OK&&out.words.empty());
        // Separate stencil (D32F + trailing S8 desc).
        dz.pixel_format=NM_FMT_DEPTH32_FLOAT;dz.flags=NM_ATT_FLAG_HAS_SEPARATE_STENCIL;dz.size_bytes=32768;
        dw.pd.sep={};dw.pd.sep.va=sva;dw.pd.sep.size_bytes=8192;dw.pd.sep.width=128;dw.pd.sep.height=64;
        dw.pd.sep.stride_bytes=128;dw.pd.sep.array_pitch_bytes=8192;dw.pd.sep.pixel_format=NM_FMT_STENCIL8;
        dw.pd.sep.layout=NM_LAYOUT_TILED_6_3;dw.pd.sep.sample_count=1;
        dw.pd.sep.flags=NM_ATT_FLAG_HAS_STENCIL_ACTIONS|(NM_LOAD_ACTION_CLEAR<<NM_ATT_FLAG_STENCIL_LOAD_SHIFT)|
                        (NM_STORE_ACTION_STORE<<NM_ATT_FLAG_STENCIL_STORE_SHIFT);
        dw.c[0].payload_bytes=sizeof(dw.pd.rp)+sizeof(dw.pd.sep);
        assert(drun()==NM_EMIT_OK);
        bool sawSepS=false;
        for(size_t j=0;j+2<out.words.size();++j)
            if(out.words[j]==pm4_pkt4_hdr(REG_A6XX_RB_STENCIL_BUFFER_BASE,2)&&out.words[j+1]==lo(sva))sawSepS=true;
        assert(sawSepS);
        // Overlapping sep stencil rejects.
        dw.pd.sep.va=dva;assert(drun()!=NM_EMIT_OK&&out.words.empty());
        // 0-color without DS rejects.
        dw.pd.rp.has_depth_stencil=0;dw.c[0].payload_bytes=sizeof(dw.pd.rp);
        assert(drun()!=NM_EMIT_OK&&out.words.empty());
        puts("Gen6 DS: 0-color D32F/D16/S8, D32F_S8, sep-S8, 3 rejects PASS");
        w=saved;
    }
    {
        // 2. Dual-src blend, blend color, cull/depth-bias/clip-clamp/wireframe/clip-distance,
        //    point/line prims, bindless sets 2..3, FS_WRITES_DEPTH, extra color formats + int blend reject.
        const auto saved=w;
        struct R3Wire {
            NmCommandBatchHeader h{};
            NmResourceDescriptor rs[4]{};
            NmCommandRecord c[12]{};
            struct {
                NmRenderPassBeginPayload rp{};
                NmRenderPipelinePayload pso{};
                NmRenderPipelineMrtExtPayload ex{};
                NmRenderPipelineLinkageExtPayload link{};
                NmRenderPipelineExt2Payload x{};
            } pd;
        } r3{};
        r3.h.magic=NM_COMMAND_BATCH_MAGIC;
        r3.h.abi_major=NM_COMMAND_BATCH_ABI_MAJOR;r3.h.abi_minor=NM_COMMAND_BATCH_ABI_MINOR;
        r3.h.backend_kind=NM_BACKEND_XNU_ADRENO;r3.h.header_bytes=sizeof(r3.h);r3.h.total_bytes=sizeof(r3);
        r3.h.address_space_generation=1;r3.h.command_count=11;r3.h.resource_count=4;
        r3.h.resources_offset=offsetof(R3Wire,rs);r3.h.resources_bytes=sizeof(r3.rs);
        r3.h.commands_offset=offsetof(R3Wire,c);r3.h.commands_bytes=11*sizeof(r3.c[0]);
        r3.h.payload_offset=offsetof(R3Wire,pd);r3.h.payload_bytes=sizeof(r3.pd);
        r3.h.relocs_offset=r3.h.fences_offset=r3.h.total_bytes;
        for(int i=0;i<4;++i)r3.rs[i]=w.rs[i];
        r3.pd.rp=rp;r3.pd.rp.has_depth_stencil=0;r3.pd.rp.color_count=1;
        r3.pd.pso=p;r3.pd.pso.cull_mode=NM_CULL_BACK;r3.pd.pso.fill_mode=1;
        r3.pd.ex.mrt_count=1;r3.pd.ex.fs_depth_regid=8;r3.pd.ex.fs_smask_regid=Invalid;
        r3.pd.ex.mrts[0]={NM_FMT_BGRA8_UNORM,15,1,NM_BLEND_ONE,NM_BLEND_ONE_MINUS_SRC1_COLOR,NM_BLEND_OP_ADD,
                          NM_BLEND_BLEND_COLOR,NM_BLEND_ONE_MINUS_BLEND_ALPHA,NM_BLEND_OP_ADD,0,0,0};
        r3.pd.ex.mrts[1].ps_output_regid=4;r3.pd.ex.mrts[1].ps_output_half=1;
        r3.pd.link=w.pd.link;r3.pd.link.flags|=NM_LINK_FLAG_DUAL_SRC_BLEND;
        r3.pd.x.clip_mask=0x3;r3.pd.x.clip_dist_03_loc=4;r3.pd.x.clip_dist_47_loc=255;
        r3.pd.x.ext2_flags=NM_EXT2_FLAG_DEPTH_CLIP_NEG1_TO_1;
        r3.c[0].opcode=NM_CMD_BEGIN_PASS;r3.c[0].payload_bytes=sizeof(r3.pd.rp);
        r3.c[1].opcode=NM_CMD_BIND_RENDER_PIPELINE;
        r3.c[1].payload_offset=sizeof(r3.pd.rp);r3.c[1].payload_bytes=sizeof(r3.pd)-sizeof(r3.pd.rp);
        r3.c[2].opcode=NM_CMD_SET_GRAPHICS_BINDLESS;r3.c[2].inline_args[0]=2;r3.c[2].inline_args[1]=desc;r3.c[2].inline_args[2]=64;
        r3.c[3].opcode=NM_CMD_SET_GRAPHICS_BINDLESS;r3.c[3].inline_args[0]=3;r3.c[3].inline_args[1]=desc;r3.c[3].inline_args[2]=64;
        r3.c[4].opcode=NM_CMD_SET_BLEND_COLOR;
        r3.c[4].inline_args[0]=uint64_t(0x3f000000u)|(uint64_t(0x3e800000u)<<32);
        r3.c[4].inline_args[1]=uint64_t(0x3f400000u)|(uint64_t(0x3f800000u)<<32);
        r3.c[5].opcode=NM_CMD_SET_DEPTH_BIAS;
        r3.c[5].inline_args[0]=uint64_t(0x3f800000u)|(uint64_t(0x40000000u)<<32);
        r3.c[5].inline_args[1]=uint64_t(0x3f000000u)|(1ull<<32);
        r3.c[5].inline_args[2]=NM_DEPTH_BIAS_FLAG_POLY_OFFSET_EN|NM_DEPTH_BIAS_FLAG_HAS_CULL_STATE|
                               (NM_CULL_FRONT<<NM_DEPTH_BIAS_CULL_SHIFT)|NM_DEPTH_BIAS_FLAG_APPLY_CLIP_MODE|
                               NM_DEPTH_BIAS_FLAG_DEPTH_CLIP_NEG1_TO_1;
        r3.c[6].opcode=NM_CMD_WAIT_FENCE; // in-pass MTLFence
        r3.c[7].opcode=NM_CMD_DRAW_PRIMITIVES;r3.c[7].inline_args[0]=NM_PRIM_POINT_LIST;r3.c[7].inline_args[1]=1ull<<32;r3.c[7].inline_args[2]=1;
        r3.c[8].opcode=NM_CMD_DRAW_PRIMITIVES;r3.c[8].inline_args[0]=NM_PRIM_LINE_LIST;r3.c[8].inline_args[1]=2ull<<32;r3.c[8].inline_args[2]=1;
        r3.c[9].opcode=NM_CMD_DRAW_PRIMITIVES;r3.c[9].inline_args[0]=NM_PRIM_LINE_STRIP;r3.c[9].inline_args[1]=2ull<<32;r3.c[9].inline_args[2]=1;
        r3.c[10].opcode=NM_CMD_END_PASS;
        auto r3run=[&](){const auto *ptr=reinterpret_cast<const uint8_t*>(&r3);
            auto st=nm_command_batch_validate_opts(ptr,sizeof(r3),1,0);
            if(st!=NM_EMIT_OK)return st;
            return nm::pm4::emit_gen6(ptr,r3.h,l,out);};
        assert(r3run()==NM_EMIT_OK);
        bool sawDualSp=false,sawDualRb=false,sawDualOut=false,sawDualMask=false,sawBlendCol=false;
        bool sawCullFront=false,sawPolyOff=false,sawClipMask=false,sawClipNeg=false,sawWire=false;
        bool sawBl2=false,sawBl3=false,sawDepthZ=false,sawPt=false,sawLine=false,sawLineStrip=false;
        for(size_t j=0;j<out.words.size();){
            const auto op=out.words[j++];const unsigned n=(op>>28)==7?op&0x3fffu:op&127u;
            const auto *v=out.words.data()+j;
            if(op==pm4_pkt4_hdr(REG_A6XX_SP_BLEND_CNTL,1)&&(v[0]&A6XX_SP_BLEND_CNTL_DUAL_COLOR_IN_ENABLE))sawDualSp=true;
            if(op==pm4_pkt4_hdr(REG_A6XX_RB_BLEND_CNTL,1)&&(v[0]&A6XX_RB_BLEND_CNTL_DUAL_COLOR_IN_ENABLE))sawDualRb=true;
            if(op==pm4_pkt4_hdr(REG_A6XX_SP_PS_OUTPUT_CNTL,1)&&(v[0]&A6XX_SP_PS_OUTPUT_CNTL_DUAL_COLOR_IN_ENABLE)&&((v[0]>>8)&255u)==8u)sawDualOut=true;
            if(op==pm4_pkt4_hdr(REG_A6XX_RB_PS_OUTPUT_CNTL,1)&&(v[0]&A6XX_RB_PS_OUTPUT_CNTL_DUAL_COLOR_IN_ENABLE)&&(v[0]&A6XX_RB_PS_OUTPUT_CNTL_FRAG_WRITES_Z))sawDepthZ=true;
            if(op==pm4_pkt4_hdr(REG_A6XX_SP_PS_OUTPUT_MASK,1)&&v[0]==0xffu)sawDualMask=true;
            if(op==pm4_pkt4_hdr(REG_A6XX_RB_BLEND_CONSTANT_RED_FP32,4)&&v[0]==0x3f000000u&&v[3]==0x3f800000u)sawBlendCol=true;
            if(op==pm4_pkt4_hdr(GRAS_SU_CNTL(A6XX).reg,1)){if(v[0]&A6XX_GRAS_SU_CNTL_CULL_FRONT)sawCullFront=true;if(v[0]&A6XX_GRAS_SU_CNTL_POLY_OFFSET)sawPolyOff=true;}
            if(op==pm4_pkt4_hdr(VPC_VS_CLIP_CULL_CNTL(A6XX).reg,1)&&(v[0]&0xffu)==3u&&((v[0]>>8)&0xffu)==4u)sawClipMask=true;
            if(op==pm4_pkt4_hdr(GRAS_CL_CNTL(A6XX).reg,1)&&(v[0]&A6XX_GRAS_CL_CNTL_ZNEAR_CLIP_DISABLE)&&!(v[0]&A6XX_GRAS_CL_CNTL_ZERO_GB_SCALE_Z))sawClipNeg=true;
            if(op==pm4_pkt4_hdr(VPC_RAST_CNTL(A6XX).reg,1)&&v[0]==POLYMODE6_LINES)sawWire=true;
            if(op==pm4_pkt4_hdr(REG_A6XX_SP_GFX_BINDLESS_BASE(2),2)&&v[0]==(lo(desc)|BINDLESS_DESCRIPTOR_64B))sawBl2=true;
            if(op==pm4_pkt4_hdr(REG_A6XX_HLSQ_BINDLESS_BASE(3),2)&&v[0]==(lo(desc)|BINDLESS_DESCRIPTOR_64B))sawBl3=true;
            if(op==pm4_pkt7_hdr(CP_DRAW_INDX_OFFSET,3)){
                if((v[0]&0x1fu)==DI_PT_POINTLIST)sawPt=true;
                if((v[0]&0x1fu)==DI_PT_LINELIST)sawLine=true;
                if((v[0]&0x1fu)==DI_PT_LINESTRIP)sawLineStrip=true;
            }
            j+=n;
        }
        assert(sawDualSp&&sawDualRb&&sawDualOut&&sawDepthZ&&sawDualMask&&sawBlendCol&&
               sawCullFront&&sawPolyOff&&sawClipMask&&sawClipNeg&&sawWire&&
               sawBl2&&sawBl3&&sawPt&&sawLine&&sawLineStrip);
        // Negative rejects: dual-src without flag, bad cull=3, bad clip_mask, line count<2.
        r3.pd.link.flags=0;assert(r3run()!=NM_EMIT_OK&&out.words.empty());r3.pd.link.flags=NM_LINK_FLAG_DUAL_SRC_BLEND;
        r3.c[5].inline_args[2]|=(3u<<NM_DEPTH_BIAS_CULL_SHIFT);assert(r3run()!=NM_EMIT_OK&&out.words.empty());
        r3.c[5].inline_args[2]&=~(3u<<NM_DEPTH_BIAS_CULL_SHIFT);
        r3.pd.x.clip_mask=0x100u;assert(r3run()!=NM_EMIT_OK&&out.words.empty());r3.pd.x.clip_mask=3u;
        r3.c[8].inline_args[1]=1ull<<32;assert(r3run()!=NM_EMIT_OK&&out.words.empty());r3.c[8].inline_args[1]=2ull<<32;
        // Expanded color formats clear + reject blend on integer format.
        r3.pd.link.flags=0;
        r3.pd.ex.mrts[0].blend_enable=0;r3.pd.ex.mrts[0].src_rgb_factor=NM_BLEND_ONE;r3.pd.ex.mrts[0].dst_rgb_factor=NM_BLEND_ZERO;
        r3.pd.ex.mrts[0].src_alpha_factor=NM_BLEND_ONE;r3.pd.ex.mrts[0].dst_alpha_factor=NM_BLEND_ZERO;
        for(unsigned fmt:{NM_FMT_A8_UNORM,NM_FMT_RG8_UNORM,NM_FMT_R16_UNORM,NM_FMT_RG11B10_FLOAT,NM_FMT_RGBA32_FLOAT,NM_FMT_R32_UINT}){
            r3.pd.rp.colors[0].pixel_format=r3.pd.pso.mrt0_format=r3.pd.ex.mrts[0].pixel_format=fmt;
            r3.pd.rp.colors[0].stride_bytes=(fmt==NM_FMT_RGBA32_FLOAT)?4096u:1024u;
            r3.pd.rp.colors[0].size_bytes=r3.rs[0].gpu_addr.size_bytes=uint64_t(r3.pd.rp.colors[0].stride_bytes)*Height;
            r3.pd.rp.colors[0].load_action=NM_LOAD_ACTION_CLEAR;
            assert(r3run()==NM_EMIT_OK);
        }
        r3.pd.ex.mrts[0].blend_enable=1;assert(r3run()!=NM_EMIT_OK&&out.words.empty());
        puts("Gen6 R3: dual-src, blend color, cull/bias/clip/wire/pts/lines, sets 2..3, FS_Z, 6 fmts, 5 rejects PASS");
        w=saved;
    }
    {
        // 3. BLIT_FILL_BUFFER (4B aligned & unaligned), BLIT_CLEAR_TEXTURE, MTLEvent SIGNAL/WAIT + event-only batch.
        struct BlitSyncWire {
            NmCommandBatchHeader h{};
            NmResourceDescriptor rs[2]{};
            NmCommandRecord c[4]{};
        } bw{};
        const uint64_t bufVa=0x100040000,texVa=0x100080000;
        bw.h.magic=NM_COMMAND_BATCH_MAGIC;
        bw.h.abi_major=NM_COMMAND_BATCH_ABI_MAJOR;bw.h.abi_minor=NM_COMMAND_BATCH_ABI_MINOR;
        bw.h.backend_kind=NM_BACKEND_XNU_ADRENO;bw.h.header_bytes=sizeof(bw.h);bw.h.total_bytes=sizeof(bw);
        bw.h.address_space_generation=1;bw.h.command_count=4;bw.h.resource_count=2;
        bw.h.resources_offset=offsetof(BlitSyncWire,rs);bw.h.resources_bytes=sizeof(bw.rs);
        bw.h.commands_offset=offsetof(BlitSyncWire,c);bw.h.commands_bytes=sizeof(bw.c);
        bw.h.payload_offset=bw.h.relocs_offset=bw.h.fences_offset=bw.h.total_bytes;
        bw.rs[0]=w.rs[0];bw.rs[0].token.id=1;bw.rs[0].gpu_addr.va=bufVa;bw.rs[0].gpu_addr.size_bytes=65536;bw.rs[0].visibility.gpu_access_mask=3;
        bw.rs[1]=w.rs[0];bw.rs[1].token.id=2;bw.rs[1].gpu_addr.va=texVa;bw.rs[1].gpu_addr.size_bytes=65536;bw.rs[1].visibility.gpu_access_mask=3;
        bw.c[0].opcode=NM_CMD_BLIT_FILL_BUFFER;bw.c[0].inline_args[0]=bufVa;bw.c[0].inline_args[1]=4096;bw.c[0].inline_args[2]=0x12345678u;
        bw.c[1].opcode=NM_CMD_BLIT_CLEAR_TEXTURE;bw.c[1].inline_args[0]=texVa;bw.c[1].inline_args[1]=64ull|(32ull<<32);
        bw.c[1].inline_args[2]=256ull|(uint64_t(NM_FMT_BGRA8_UNORM)<<32)|(uint64_t(NM_LAYOUT_LINEAR)<<48);
        bw.c[1].inline_args[3]=uint64_t(0x3f800000u);bw.c[1].inline_args[4]=uint64_t(0x3f800000u)<<32;
        bw.c[2].opcode=NM_CMD_SIGNAL_FENCE;bw.c[2].inline_args[0]=bufVa;bw.c[2].inline_args[1]=7;
        bw.c[3].opcode=NM_CMD_WAIT_FENCE;bw.c[3].inline_args[0]=bufVa;bw.c[3].inline_args[1]=7;bw.c[3].inline_args[2]=1;
        auto brun=[&](){const auto *ptr=reinterpret_cast<const uint8_t*>(&bw);
            auto st=nm_command_batch_validate_opts(ptr,sizeof(bw),1,0);
            if(st!=NM_EMIT_OK)return st;
            return nm::pm4::emit_gen6(ptr,bw.h,l,out);};
        assert(brun()==NM_EMIT_OK);
        assert(std::count(out.words.begin(),out.words.end(),pm4_pkt7_hdr(CP_BLIT,1))==2);
        assert(std::count(out.words.begin(),out.words.end(),pm4_pkt7_hdr(CP_MEM_WRITE,4))==1);
        assert(std::count(out.words.begin(),out.words.end(),pm4_pkt7_hdr(CP_WAIT_REG_MEM,6))==1);
        // Unaligned byte fill.
        bw.c[0].inline_args[0]=bufVa+1;bw.c[0].inline_args[1]=5000;bw.c[0].inline_args[2]=0xab;
        assert(brun()==NM_EMIT_OK);
        // Rejects: gpu_poll > UINT32_MAX, unaligned event VA.
        bw.c[3].inline_args[1]=1ull<<32;assert(brun()!=NM_EMIT_OK&&out.words.empty());
        bw.c[3].inline_args[1]=7;bw.c[3].inline_args[0]=bufVa+4;assert(brun()!=NM_EMIT_OK&&out.words.empty());
        // Event-only batch.
        bw.c[0]=bw.c[2];bw.h.command_count=1;bw.h.commands_bytes=sizeof(bw.c[0]);
        assert(brun()==NM_EMIT_OK&&(out.segments[0].flags&NM_IB_SEG_HAS_POST_BARRIER));
        puts("Gen6 blits+sync: FILL_BUFFER(aligned+unaligned), CLEAR_TEXTURE, SIGNAL/WAIT_FENCE, 2 rejects PASS");
    }
    {
        // 4. Active VFD binding + tight IB budget must return OUT_OF_CAPACITY, never UNSUPPORTED_FEATURE.
        struct VfdCapWire {
            NmCommandBatchHeader h{};
            NmResourceDescriptor rs[5]{};
            NmCommandRecord c[8]{};
            decltype(w.pd) data{};
        } vw{};
        vw.h=w.h;vw.data=w.pd;std::copy_n(w.rs,5,vw.rs);
        vw.h.total_bytes=sizeof(vw);
        vw.h.resources_offset=offsetof(VfdCapWire,rs);
        vw.h.commands_offset=offsetof(VfdCapWire,c);
        vw.h.payload_offset=offsetof(VfdCapWire,data);
        vw.h.payload_bytes=sizeof(vw.data);
        vw.h.relocs_offset=vw.h.fences_offset=vw.h.total_bytes;
        vw.h.command_count=8;vw.h.commands_bytes=sizeof(vw.c);
        vw.c[0]=w.c[0]; // BEGIN_PASS
        vw.c[1]=w.c[1]; // SET_PIPELINE
        vw.c[2]=w.c[11]; // SET_VERTEX_INPUT (valid VFD binding)
        vw.c[3]=w.c[2]; // SET_VIEWPORT
        vw.c[4]=w.c[3]; // DRAW #1
        vw.c[5]=w.c[1]; // SET_PIPELINE
        vw.c[6]=w.c[3]; // DRAW #2 (overflows 512-dword IB inside program/vertex_input)
        vw.c[7]=w.c[4]; // END_PASS
        auto vlim=l;vlim.max_dwords_per_ib=512;
        const auto *ptr=reinterpret_cast<const uint8_t*>(&vw);
        assert(nm_command_batch_validate_opts(ptr,sizeof(vw),1,0)==NM_EMIT_OK);
        assert(nm::pm4::emit_gen6(ptr,vw.h,vlim,out)==NM_EMIT_ERR_OUT_OF_CAPACITY);
        assert(out.words.empty()&&out.segments.empty());
        puts("Gen6 VFD capacity overflow returns NM_EMIT_ERR_OUT_OF_CAPACITY PASS");
    }
    puts("Gen6: two passes, 4 draws, 5 blend operations, clear, texture tables, feedback, partial D32, indexed, VFD, 24 rejection cases PASS");
}

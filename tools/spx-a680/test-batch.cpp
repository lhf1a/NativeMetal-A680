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
    // WindowServer batch topology, not a pixel replay. Keep the same BO
    // leases and vary the number of passes and draws independently.
    {
        struct LargeWire {
            NmCommandBatchHeader header;
            NmResourceDescriptor resources[5];
            NmCommandRecord cmds[4097];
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
            assert(np && nd>=np && nc>=2*np+3*nd && nc<=4097);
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
            assert(out.words.size()<=budget&&out.words.size()<=262144&&out.segments.size()==1);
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
             {43,214,1532},{56,283,1926},{86,322,2320},{42,208,1391}}){
            failed+=large(v[0],v[1],v[2],desktop,0)!=NM_EMIT_OK;
        }
        assert(large(32,32,160,1024,0)!=NM_EMIT_OK);
        assert(large(1,500,1502,desktop,0)==NM_EMIT_OK);
        assert(large(1,600,1802,desktop,0)!=NM_EMIT_OK);
        assert(large(1,1,4096,desktop,0)==NM_EMIT_OK);
        assert(large(1,1,4097,desktop,0)==NM_EMIT_ERR_UNSUPPORTED_FEATURE);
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
    assert(ok==NM_EMIT_OK&&out.words.size()==494&&out.segments.size()==1);
    auto reject=[&](){assert(run()!=NM_EMIT_OK);assert(out.words.empty() && out.segments.empty());};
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
    // Keep this existing failure observable to clients, including its code.
    assert(run()==NM_EMIT_ERR_UNSUPPORTED_FEATURE&&out.words.empty()&&out.segments.empty());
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
    assert(vertex_input(stream,vi,valid));
    vi.attrs[0].buffer_index=1;
    assert(!vertex_input(stream,vi,valid));
    vi.attrs[0].buffer_index=0;vi.bindings[0].size_bytes=256;
    assert(!vertex_input(stream,vi,valid));
    puts("Gen6: two passes, 4 draws, 5 blend operations, clear, texture tables, feedback, partial D32, indexed, VFD, 24 rejection cases PASS");
}

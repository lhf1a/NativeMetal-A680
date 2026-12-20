// SPDX-License-Identifier: BSD-2-Clause-Patent
// Gen6 consumes only a validated NMCB with a matching single linear PSO.
// No real hardware, host pointers or mapped memory involved here.
#include "../../cpp/pm4-a680/sysmem.cpp"
#include <cassert>
#include <vector>

struct TestWire {
    NmCommandBatchHeader h{};
    NmResourceDescriptor rs[4]{};
    NmCommandRecord c[5]{};
    struct {
        NmRenderPassBeginPayload rp{};
        NmRenderPipelinePayload pso{};
        NmRenderPipelineMrtExtPayload ex{};
        NmRenderPipelineLinkageExtPayload link{};
    } pd;
};
int main(){
    TestWire w{};
    const uint64_t rt=0x100010000,vs=0x100080000,fs=0x1000a0000,desc=0x1000c0000;
    auto &h=w.h; h.magic=NM_COMMAND_BATCH_MAGIC;
    h.abi_major=NM_COMMAND_BATCH_ABI_MAJOR;h.abi_minor=NM_COMMAND_BATCH_ABI_MINOR;
    h.backend_kind=NM_BACKEND_XNU_ADRENO;h.header_bytes=sizeof(h);h.total_bytes=sizeof(w);
    h.address_space_generation=1;h.command_count=5;h.resource_count=4;
    h.resources_offset=offsetof(TestWire,rs);h.resources_bytes=sizeof(w.rs);
    h.commands_offset=offsetof(TestWire,c);h.commands_bytes=sizeof(w.c);
    h.payload_offset=offsetof(TestWire,pd);h.payload_bytes=sizeof(w.pd);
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
    auto ok=run();if(ok!=NM_EMIT_OK)std::fprintf(stderr,"positive control status=%d\n",int(ok));
    assert(ok==NM_EMIT_OK&&out.words.size()==492&&out.segments.size()==1);
    auto reject=[&](){assert(run()!=NM_EMIT_OK);assert(out.words.empty() && out.segments.empty());};
    c.layout=NM_LAYOUT_UBWC_4;reject();c.layout=NM_LAYOUT_LINEAR;
    p.blend_enable=1;reject();p.blend_enable=0;
    w.c[3].opcode=NM_CMD_DRAW_INDEXED_PRIMITIVES;reject();w.c[3].opcode=NM_CMD_DRAW_PRIMITIVES;
    w.rs[0].visibility.gpu_access_mask=1;reject();w.rs[0].visibility.gpu_access_mask=3;
    w.rs[3].gpu_addr.size_bytes=127;reject();w.rs[3].gpu_addr.size_bytes=4096;
    w.c[1].inline_args[2]=desc;reject();w.c[1].inline_args[2]=0;
    rp.render_mode=NM_RENDER_MODE_GMEM;reject();rp.render_mode=NM_RENDER_MODE_SYSMEM;
    w.rs[0].gpu_addr.address_space_generation=2;reject();w.rs[0].gpu_addr.address_space_generation=1;
    assert(run()==NM_EMIT_OK);
    puts("NMCB Gen6: valid, 8 negative cases, replay PASS");
}

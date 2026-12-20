// SPDX-License-Identifier: BSD-2-Clause-Patent
// Gen6 consumes only a validated NMCB with a matching single linear PSO.
// No real hardware, host pointers or mapped memory involved here.
#include "../../cpp/pm4-a680/sysmem.cpp"
#include <cassert>
#include <vector>

struct TestWire {
    NmCommandBatchHeader h{};
    NmResourceDescriptor rs[5]{};
    NmCommandRecord c[16]{};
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
    h.resources_offset=offsetof(TestWire,rs);h.resources_bytes=4*sizeof(w.rs[0]);
    h.commands_offset=offsetof(TestWire,c);h.commands_bytes=h.command_count*sizeof(*w.c);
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
    l.max_dwords_per_ib=512;reject();l.max_dwords_per_ib=16384;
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

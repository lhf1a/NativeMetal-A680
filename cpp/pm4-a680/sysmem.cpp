// SPDX-License-Identifier: BSD-2-Clause-Patent
// Gen6 SYSMEM path. Only Mesa's pinned register definitions are shared with
// pm4-a740. No A7xx restore, binning, GMEM, VSC or privileged register writes.
#include "pm4_a740/mesa_a740_regs.hpp"
#include "air_to_nir/air_to_nir_cabi.h"
#include "descriptor.hpp"
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <initializer_list>

namespace {
constexpr uint32_t Width=256, Height=128, Pitch=Width*4, Bytes=Pitch*Height;
constexpr size_t Page=4096, PSOffset=256, Table=512, XY=1024, Color=1152;
constexpr uint32_t Invalid=0xfc;
constexpr uint32_t lo(uint64_t x) { return uint32_t(x); }
constexpr uint32_t hi(uint64_t x) { return uint32_t(x>>32); }

struct Pipeline {
    NmAirVsFsLinkage link{};
    uint32_t vs_full, ps_full, vertex_id, color_id;
    uint32_t vs_blocks, ps_blocks;
};
struct Stream {
    uint32_t *out;
    size_t capacity;
    size_t n=0;
    bool good=true;
    void word(uint32_t w) {
        if(n>=capacity) {good=false;return;}
        out[n++]=w;
    }
    void reg(fd_reg_pair p) {
        if(p.reg<0x8000 || p.reg>0xbbff || hi(p.value)) {good=false;return;}
        word(pm4_pkt4_hdr(uint16_t(p.reg),1));
        word(lo(p.value));
    }
    void address(uint32_t r,uint64_t va) {
        if(r<0x8000 || r>=0xbbff){good=false;return;}
        word(pm4_pkt4_hdr(uint16_t(r),2));
        word(lo(va)); word(hi(va));
    }
    void cmd(enum adreno_pm4_type3_packets op,std::initializer_list<uint32_t> values) {
        word(pm4_pkt7_hdr(op,values.size()));
        for(auto v:values)word(v);
    }
};

bool valid_spans(uint64_t code,uint64_t rt,uint64_t done) {
    auto ok=[](uint64_t base,uint64_t size){
        return !(base&(Page-1)) && base>=0x100000000ull && base<=0x200000000ull-size;
    };
    return ok(code,Page) && ok(rt,Bytes) && ok(done,Page) && code!=done &&
        !(rt<=code && code<rt+Bytes) && !(rt<=done && done<rt+Bytes);
}

// No runtime shader or external address injection: exactly the inspected
// runtime_examples vertex/fragment pair. Check reflection BEFORE emitting PM4.
bool link(Pipeline &p, const NmAirCompiledShader &v,const NmAirCompiledShader &f) {
    const auto &vs=v.reflection;const auto &fs=f.reflection;
    auto pinned=[](const NmAirCompiledShader &sh,const char *expected) {
        char hash[65]={};
        for(unsigned i=0;i<32;i++)std::snprintf(hash+2*i,3,"%02x",unsigned(sh.reflection.binary_sha256[i]));
        return !std::strcmp(hash,expected);
    };
    if(!v.ir3_bytes || !f.ir3_bytes || v.ir3_byte_count!=256 || f.ir3_byte_count!=128 ||
        !pinned(v,"7d354456e54155a8fef22f5e4f1075b93e908a294d212387eaa5529dc24a2e06") ||
        !pinned(f,"e4577b84bd3ef5a34ca8fdec77434e8cbe5dbe32c275f7f47046e6e3bdbc60bf") ||
        vs.chip_id!=NM_AIR_CHIP_ADRENO_680_1 || fs.chip_id!=vs.chip_id ||
        vs.stage!=NM_AIR_STAGE_VERTEX || fs.stage!=NM_AIR_STAGE_FRAGMENT ||
        vs.flags!=0x10a || fs.flags!=0x800106 || vs.vs_vertex_id_regid!=0 ||
        vs.vs_instance_id_regid!=Invalid || vs.vs_pos_regid!=13 ||
        vs.full_reg_footprint!=6 || fs.full_reg_footprint!=1 || vs.half_reg_footprint || fs.half_reg_footprint ||
        vs.pvtmem_size_bytes || fs.pvtmem_size_bytes || vs.branchstack || fs.branchstack ||
        vs.constlen_vec4s!=8 || fs.constlen_vec4s || vs.instrlen_blocks!=2 || fs.instrlen_blocks!=1 ||
        vs.imm_word_count || fs.imm_word_count || vs.binding_count!=2 || !vs.bindings || fs.binding_count ||
        vs.attr_in || fs.total_in!=4 || fs.fs_mrt_regid[0] || fs.fs_mrt_written_mask!=1 ||
        fs.num_sampler_prefetch) return false;
    for(unsigned i=0;i<2;i++) {
        const auto &b=vs.bindings[i];
        if(b.kind!=NM_AIR_BIND_BUFFER_DEVICE || b.access!=NM_AIR_ACCESS_READ ||
           b.desc_set || b.desc_slot!=i || b.metal_index!=i || b.type_size!=8*(i+1))return false;
    }
    auto &l=p.link;
    if(nm_air_link_vs_fs(&vs,&fs,&l)!=NM_AIR_OK || l.vs_out_count!=2 ||
        l.sp_out_reg_count!=1 || l.sp_vpc_dst_count!=1 || l.num_nonpos_var!=4 ||
        l.stride_in_vpc!=8 || l.pos_loc!=4 || l.clip_mask || l.varmask[0]!=15 ||
        l.vs_out_reg[0]!=0x0f0d0f11 || l.vs_vpc_dst[0]!=0x400 || l.vpc_interp_mode[0]!=0x55)
        return false;
    p.vs_full=vs.full_reg_footprint;p.ps_full=fs.full_reg_footprint;
    p.vertex_id=vs.vs_vertex_id_regid;p.color_id=fs.fs_mrt_regid[0];
    p.vs_blocks=vs.instrlen_blocks;p.ps_blocks=fs.instrlen_blocks;
    return true;
}

void program(Stream &s,const Pipeline &p,uint64_t code,uint64_t frag,uint64_t descriptors){
    const auto &l=p.link;
    s.reg(A6XX_SP_MODE_CNTL(.constant_demotion_enable=true,.isammode=ISAMMODE_GL));
    s.reg(SP_UPDATE_CNTL(A6XX,.vs_state=true,.hs_state=true,.ds_state=true,.gs_state=true,
                         .fs_state=true,.gfx_uav=true));
    s.reg(SP_VS_CONST_CONFIG(A6XX,.constlen=8,.enabled=true));
    s.reg(SP_HS_CONST_CONFIG(A6XX));s.reg(SP_DS_CONST_CONFIG(A6XX));s.reg(SP_GS_CONST_CONFIG(A6XX));
    s.reg(SP_PS_CONST_CONFIG(A6XX,.enabled=true));
    s.reg(A6XX_SP_VS_CONFIG(.bindless_tex=true,.enabled=true));
    s.reg(A6XX_SP_HS_CONFIG());s.reg(A6XX_SP_DS_CONFIG());s.reg(A6XX_SP_GS_CONFIG());
    s.reg(A6XX_SP_PS_CONFIG(.enabled=true));
    s.reg(SP_GFX_USIZE(A6XX));
    s.reg(A6XX_SP_VS_CNTL_0(.fullregfootprint=p.vs_full,.mergedregs=true));
    s.reg(A6XX_SP_VS_INSTR_SIZE(p.vs_blocks));
    s.reg(A6XX_SP_VS_PROGRAM_COUNTER_OFFSET());
    s.address(REG_A6XX_SP_VS_BASE,code);
    s.reg(A6XX_SP_VS_PVT_MEM_PARAM());s.reg(A6XX_SP_VS_PVT_MEM_SIZE());
    s.reg(A6XX_SP_VS_PVT_MEM_STACK_OFFSET());
    s.reg(A6XX_SP_PS_CNTL_0(.fullregfootprint=p.ps_full,.threadsize=THREAD128,
                            .varying=true,.inoutregoverlap=true,.mergedregs=true));
    s.reg(A6XX_SP_PS_INSTR_SIZE(p.ps_blocks));
    s.reg(A6XX_SP_PS_PROGRAM_COUNTER_OFFSET());
    s.address(REG_A6XX_SP_PS_BASE,frag);
    s.reg(A6XX_SP_PS_PVT_MEM_PARAM());s.reg(A6XX_SP_PS_PVT_MEM_SIZE());
    s.reg(A6XX_SP_PS_PVT_MEM_STACK_OFFSET());
    s.reg(A6XX_SP_PS_INITIAL_TEX_LOAD_CNTL(.ij_write_disable=true));
    s.reg(A6XX_VFD_MODE_CNTL(.vertex=true,.instance=true));
    s.reg(A6XX_VFD_CNTL_0());
    s.reg(A6XX_VFD_CNTL_1(.regid4vtx=p.vertex_id,.regid4inst=Invalid,.regid4primid=Invalid,.regid4viewid=Invalid));
    s.reg(A6XX_VFD_CNTL_2(.regid_hsrelpatchid=Invalid,.regid_invocationid=Invalid));
    s.reg(A6XX_VFD_CNTL_3(.regid_dsprimid=Invalid,.regid_dsrelpatchid=Invalid,.regid_tessx=Invalid,.regid_tessy=Invalid));
    s.reg(A6XX_VFD_CNTL_4(.regid_dsviewid=Invalid));
    s.reg(A6XX_VFD_CNTL_5(.regid_gsheader=Invalid,.regid_gsviewid=Invalid));
    s.reg(A6XX_VFD_CNTL_6());
    for(int i=0;i<32;i++)s.reg(A6XX_VFD_VERTEX_BUFFER_SIZE(i,0));
    s.reg(A6XX_VFD_INSTANCE_START_OFFSET(0));s.reg(A6XX_VFD_INDEX_OFFSET(0));
    s.reg(A6XX_SP_VS_OUTPUT_CNTL(.out=l.vs_out_count));
    s.reg(A6XX_SP_VS_OUTPUT_REG(0,.dword=l.vs_out_reg[0]));
    s.reg(A6XX_SP_VS_VPC_DEST_REG(0,.dword=l.vs_vpc_dst[0]));
    s.reg(PC_VS_CNTL(A6XX,.stride_in_vpc=l.stride_in_vpc));
    s.reg(PC_PS_CNTL(A6XX));
    s.reg(VPC_VS_CNTL(A6XX,.stride_in_vpc=l.stride_in_vpc,.positionloc=l.pos_loc,.psizeloc=l.psize_loc));
    s.reg(VPC_VS_CLIP_CULL_CNTL(A6XX,.clip_dist_03_loc=255,.clip_dist_47_loc=255));
    s.reg(VPC_VS_CLIP_CULL_CNTL_V2(A6XX,.clip_dist_03_loc=255,.clip_dist_47_loc=255));
    s.reg(VPC_VS_SIV_CNTL(A6XX,.layerloc=255,.viewloc=255,.shadingrateloc=255));
    s.reg(VPC_VS_SIV_CNTL_V2(A6XX,.layerloc=255,.viewloc=255,.shadingrateloc=255));
    s.reg(GRAS_CL_VS_CLIP_CULL_DISTANCE(A6XX));s.reg(GRAS_SU_VS_SIV_CNTL(A6XX));
    s.reg(VPC_PS_CNTL(A6XX,.numnonposvar=l.num_nonpos_var,.primidloc=l.primid_loc,
                      .varying=true,.viewidloc=l.viewid_loc));
    for(int i=0;i<4;i++)s.reg(VPC_VARYING_LM_TRANSFER_CNTL_DISABLE(A6XX,i,~l.varmask[i]));
    for(int i=0;i<8;i++){
        s.reg(VPC_VARYING_INTERP_MODE_MODE(A6XX,i,l.vpc_interp_mode[i]));
        s.reg(VPC_VARYING_REPLACE_MODE_MODE(A6XX,i,l.vpc_ps_repl_mode[i]));
    }
    s.reg(SP_REG_PROG_ID_0(A6XX,.faceregid=Invalid,.sampleid=Invalid,.samplemask=Invalid,.centerrhw=Invalid));
    s.reg(SP_REG_PROG_ID_1(A6XX,.ij_persp_pixel=Invalid,.ij_linear_pixel=Invalid,
                          .ij_persp_centroid=Invalid,.ij_linear_centroid=Invalid));
    s.reg(SP_REG_PROG_ID_2(A6XX,.ij_persp_sample=Invalid,.ij_linear_sample=Invalid,
                          .xycoordregid=Invalid,.zwcoordregid=Invalid));
    s.reg(SP_REG_PROG_ID_3(A6XX,.linelengthregid=Invalid,.foveationqualityregid=Invalid));
    s.reg(SP_PS_WAVE_CNTL(A6XX,.threadsize=THREAD128,.varyings=true));
    s.reg(GRAS_CL_INTERP_CNTL(A6XX));
    s.reg(A6XX_RB_INTERP_CNTL(.interp_en=true));
    s.reg(A6XX_RB_PS_INPUT_CNTL());s.reg(A6XX_RB_PS_SAMPLEFREQ_CNTL());
    s.reg(GRAS_LRZ_PS_INPUT_CNTL(A6XX));s.reg(A6XX_GRAS_LRZ_PS_SAMPLEFREQ_CNTL());
    s.reg(A6XX_SP_PS_OUTPUT_CNTL(.depth_regid=Invalid,.sampmask_regid=Invalid,.stencilref_regid=Invalid));
    s.reg(A6XX_SP_PS_OUTPUT_REG(0,.regid=p.color_id));
    for(int i=1;i<8;i++)s.reg(A6XX_SP_PS_OUTPUT_REG(i,.regid=Invalid));
    s.reg(A6XX_RB_PS_OUTPUT_CNTL());s.reg(A6XX_RB_PS_MRT_CNTL(.mrt=1));s.reg(A6XX_SP_PS_MRT_CNTL(.mrt=1));
    s.reg(A6XX_SP_PS_OUTPUT_MASK(.dword=15));s.reg(A6XX_RB_PS_OUTPUT_MASK(.dword=15));
    const uint64_t table=descriptors|BINDLESS_DESCRIPTOR_64B;
    s.address(REG_A6XX_SP_GFX_BINDLESS_BASE(0),table);
    s.address(REG_A6XX_HLSQ_BINDLESS_BASE(0),table);
    s.reg(SP_UPDATE_CNTL(A6XX,.gfx_bindless=1));
    s.cmd(CP_LOAD_STATE6_GEOM,{lo(CP_LOAD_STATE6_0(.state_type=ST6_SHADER,.state_src=SS6_INDIRECT,
          .state_block=SB6_VS_SHADER,.num_unit=p.vs_blocks).value),lo(code),hi(code)});
    s.cmd(CP_LOAD_STATE6_FRAG,{lo(CP_LOAD_STATE6_0(.state_type=ST6_SHADER,.state_src=SS6_INDIRECT,
          .state_block=SB6_FS_SHADER,.num_unit=p.ps_blocks).value),lo(frag),hi(frag)});
}

void framebuffer(Stream &s,uint64_t target) {
    constexpr auto mode=RENDERING_PASS;
    s.cmd(CP_WAIT_FOR_IDLE,{});
    s.cmd(CP_SET_DRAW_STATE,{lo(CP_SET_DRAW_STATE__0(0,.disable_all_groups=true).value),0,0});
    s.cmd(CP_SET_MARKER,{A6XX_CP_SET_MARKER_0_MODE(RM6_DIRECT_RENDER)});
    s.cmd(CP_SKIP_IB2_ENABLE_GLOBAL,{0});
    s.cmd(CP_SKIP_IB2_ENABLE_LOCAL,{0});
    s.cmd(CP_SET_VISIBILITY_OVERRIDE,{1});
    s.reg(RB_CCU_CNTL(A6XX,.color_offset=4*65536));
    s.reg(GRAS_SC_BIN_CNTL(A6XX,.render_mode=mode,.buffers_location=BUFFERS_IN_SYSMEM));
    s.reg(RB_CNTL(A6XX,.render_mode=mode,.buffers_location=BUFFERS_IN_SYSMEM));
    s.reg(A6XX_VFD_RENDER_MODE(mode));
    auto render=RB_RENDER_CNTL(A6XX,.ccusinglecachelinesize=2);
    s.cmd(CP_REG_WRITE,{TRACK_RENDER_CNTL,render.reg,lo(render.value)});
    s.reg(GRAS_SC_CNTL(A6XX,.ccusinglecachelinesize=2));
    s.reg(GRAS_MODE_CNTL(A6XX,.dword=2));
    s.reg(A6XX_RB_MODE_CNTL(.dword=0x10));
    s.reg(A6XX_RB_WINDOW_OFFSET());s.reg(A6XX_RB_RESOLVE_WINDOW_OFFSET());
    s.reg(SP_WINDOW_OFFSET(A6XX));s.reg(A6XX_TPL1_WINDOW_OFFSET());
    s.reg(GRAS_CL_ARRAY_SIZE(A6XX,0));
    s.reg(GRAS_SC_SCREEN_SCISSOR_CNTL(A6XX));
    s.reg(GRAS_SC_WINDOW_SCISSOR_TL(A6XX,.x=0,.y=0));
    s.reg(GRAS_SC_WINDOW_SCISSOR_BR(A6XX,.x=Width-1,.y=Height-1));
    s.reg(GRAS_SC_SCREEN_SCISSOR_TL(A6XX,0,.x=0,.y=0));
    s.reg(GRAS_SC_SCREEN_SCISSOR_BR(A6XX,0,.x=Width-1,.y=Height-1));
    s.reg(GRAS_SC_VIEWPORT_SCISSOR_TL(A6XX,0,.x=0,.y=0));
    s.reg(GRAS_SC_VIEWPORT_SCISSOR_BR(A6XX,0,.x=Width-1,.y=Height-1));
    s.reg(GRAS_CL_VIEWPORT_XOFFSET(A6XX,0,.gras_cl_viewport_xoffset=128.0f));
    s.reg(GRAS_CL_VIEWPORT_XSCALE(A6XX,0,.gras_cl_viewport_xscale=128.0f));
    s.reg(GRAS_CL_VIEWPORT_YOFFSET(A6XX,0,.gras_cl_viewport_yoffset=64.0f));
    s.reg(GRAS_CL_VIEWPORT_YSCALE(A6XX,0,.gras_cl_viewport_yscale=-64.0f));
    s.reg(GRAS_CL_VIEWPORT_ZOFFSET(A6XX,0,.gras_cl_viewport_zoffset=0.0f));
    s.reg(GRAS_CL_VIEWPORT_ZSCALE(A6XX,0,.gras_cl_viewport_zscale=1.0f));
    s.reg(GRAS_CL_VIEWPORT_ZCLAMP_MIN(A6XX,0,0.0f));s.reg(GRAS_CL_VIEWPORT_ZCLAMP_MAX(A6XX,0,1.0f));
    s.reg(RB_VIEWPORT_ZCLAMP_MIN(A6XX,0.0f));s.reg(RB_VIEWPORT_ZCLAMP_MAX(A6XX,1.0f));
    s.reg(GRAS_CL_GUARDBAND_CLIP_ADJ(A6XX,.horz=255,.vert=255));
    s.reg(GRAS_CL_CNTL(A6XX,.zero_gb_scale_z=true,.vp_clip_code_ignore=true));
    s.reg(GRAS_SU_CNTL(A6XX,.linehalfwidth=0.5f));
    s.reg(PC_CNTL(A6XX));
    s.reg(PC_STEREO_RENDERING_CNTL(A6XX));s.reg(A6XX_VFD_STEREO_RENDERING_CNTL());
    s.reg(VPC_RAST_STREAM_CNTL(A6XX));s.reg(VPC_SO_CNTL(A6XX));
    s.reg(VPC_SO_OVERRIDE(A6XX,true));
    s.reg(VPC_RAST_CNTL(A6XX,POLYMODE6_TRIANGLES));
    s.reg(PC_DGEN_RAST_CNTL(A6XX,POLYMODE6_TRIANGLES));
    s.reg(A6XX_RB_DEPTH_CNTL());s.reg(A6XX_RB_STENCIL_CNTL());s.reg(GRAS_SU_DEPTH_CNTL(A6XX));
    s.reg(A6XX_RB_LRZ_CNTL());s.reg(GRAS_LRZ_CNTL(A6XX));s.reg(A6XX_RB_DEPTH_PLANE_CNTL());
    s.reg(GRAS_SU_DEPTH_PLANE_CNTL(A6XX));
    s.reg(A6XX_TPL1_RAS_MSAA_CNTL());s.reg(A6XX_TPL1_DEST_MSAA_CNTL(.msaa_disable=true));
    s.reg(GRAS_SC_RAS_MSAA_CNTL(A6XX));s.reg(GRAS_SC_DEST_MSAA_CNTL(A6XX,.msaa_disable=true));
    s.reg(A6XX_RB_RAS_MSAA_CNTL());s.reg(A6XX_RB_DEST_MSAA_CNTL(.msaa_disable=true));
    s.reg(A6XX_RB_MSAA_SAMPLE_POS_CNTL());s.reg(GRAS_SC_MSAA_SAMPLE_POS_CNTL(A6XX));
    s.reg(A6XX_RB_DITHER_CNTL());s.reg(SP_BLEND_CNTL(A6XX));
    s.reg(A6XX_RB_BLEND_CNTL(.sample_mask=0xffff));
    s.reg(A6XX_RB_SRGB_CNTL());s.reg(A6XX_SP_SRGB_CNTL());
    s.reg(GRAS_LRZ_MRT_BUFFER_INFO_0(A6XX,.color_format=FMT6_8_8_8_8_UNORM));
    s.reg(RB_MRT_BUF_INFO(A6XX,0,.color_format=FMT6_8_8_8_8_UNORM,.color_tile_mode=TILE6_LINEAR,.color_swap=WXYZ));
    s.reg(A6XX_RB_MRT_PITCH(0,.rb_mrt_pitch=Pitch));s.reg(A6XX_RB_MRT_ARRAY_PITCH(0,.rb_mrt_array_pitch=Bytes));
    s.address(REG_A6XX_RB_MRT_BASE(0),target);
    s.reg(A6XX_RB_MRT_BASE_GMEM(0,.dword=0));
    s.reg(A6XX_SP_PS_MRT_REG(0,.color_format=FMT6_8_8_8_8_UNORM));
    s.reg(A6XX_RB_MRT_CONTROL(0,.component_enable=15));
    s.reg(A6XX_RB_MRT_BLEND_CONTROL(0,.rgb_src_factor=FACTOR_ONE,.alpha_src_factor=FACTOR_ONE));
    for(int i=1;i<8;++i) {
        s.reg(A6XX_RB_MRT_CONTROL(i));s.reg(RB_MRT_BUF_INFO(A6XX,i));s.reg(A6XX_SP_PS_MRT_REG(i));
    }
}

// Two private R32_UINT buffer descriptors. The AIR VS indexes six floats
// of XY data and twelve floats of RGBA data by vertex ID; no VFD reads.
bool constants(uint8_t *page,uint64_t code){
    auto descriptor=[&](size_t slot,uint64_t a,uint32_t count){
        uint32_t d[16]{};
        if(nm_spx_gen6_buffer(a,count*4,d)!=NM_EMIT_OK)return false;
        std::memcpy(page+Table+64*slot,d,sizeof(d));
        return true;
    };
    if(!descriptor(0,code+XY,6)||!descriptor(1,code+Color,12))return false;
    constexpr float xy[]={-.75f,-.75f,.75f,-.75f,0.f,.75f};
    // All vertices use the same flat color; avoid provoking-vertex ambiguity.
    constexpr float color[]={0.f,1.f,0.f,1.f,0.f,1.f,0.f,1.f,0.f,1.f,0.f,1.f};
    std::memcpy(page+XY,xy,sizeof(xy));std::memcpy(page+Color,color,sizeof(color));
    return true;
}

size_t draw(const Pipeline &p,uint64_t code,uint64_t rt,uint64_t done,
            uint32_t *words,size_t cap,uint64_t frag=0,uint64_t descriptors=0) {
    if(!words || cap<512)return 0;
    if(!frag && !descriptors){
        if(!valid_spans(code,rt,done))return 0;
        frag=code+PSOffset;descriptors=code+Table;
    }else if(!frag || !descriptors || !code || !rt || !done) return 0;
    Stream s{words,cap};
    framebuffer(s,rt);
    program(s,p,code,frag,descriptors);
    s.cmd(CP_WAIT_FOR_ME,{});
    const auto draw0=CP_DRAW_INDX_OFFSET_0(.prim_type=DI_PT_TRILIST,
        .source_select=DI_SRC_SEL_AUTO_INDEX,.vis_cull=USE_VISIBILITY);
    s.cmd(CP_DRAW_INDX_OFFSET,{lo(draw0.value),1,3});
    s.cmd(CP_WAIT_FOR_IDLE,{});
    s.cmd(CP_EVENT_WRITE,{0x1d,lo(done),hi(done),0x6805d001}); // PC_CCU_FLUSH_COLOR_TS
    s.cmd(CP_WAIT_FOR_IDLE,{});s.cmd(CP_WAIT_MEM_WRITES,{});s.cmd(CP_WAIT_FOR_ME,{});
    s.cmd(CP_SET_VISIBILITY_OVERRIDE,{0});
    s.cmd(CP_SET_DRAW_STATE,{lo(CP_SET_DRAW_STATE__0(0,.disable_all_groups=true).value),0,0});
    return s.good?s.n:0;
}
} // namespace

// Only the local Rust backend calls this symbol; all VAs are kernel BOs.
// The compiler and linkage object live until both IR3 images have been copied.
extern "C" __attribute__((visibility("hidden")))
size_t nm_spx_build_triangle(const uint8_t *mtlb,size_t length,uint8_t *page,
                            uint64_t code,uint64_t rt,uint64_t done,uint32_t *ib,size_t cap) {
    if(!mtlb || !page || !ib || length<32 || length>65536 || !valid_spans(code,rt,done))return 0;
    NmAirCompiler *compiler=nullptr;
    if(nm_air_compiler_create(NM_AIR_CHIP_ADRENO_680_1,&compiler)!=NM_AIR_OK || !compiler)return 0;
    NmAirCompiledShader v{},f{};
    auto stage=[&](const char *name,bool fs,NmAirCompiledShader &out) {
        NmAirCompileRequest rq{};
        rq.metallib_bytes=mtlb;rq.metallib_size=length;rq.function_name=name;
        rq.flags=NM_AIR_FLAG_BINDLESS|NM_AIR_FLAG_VERIFY_MTLB_SHA;
        if(fs)rq.flags|=NM_AIR_FLAG_FS_DESC_SET_1;
        return nm_air_compile(compiler,&rq,&out);
    };
    size_t n=0;
    Pipeline p{};
    const auto vs=stage("colored_vertex",false,v);
    const auto fs=stage("colored_fragment",true,f);
    if(vs==NM_AIR_OK && fs==NM_AIR_OK && link(p,v,f)) {
        std::memset(page,0,Page);
        std::memcpy(page,v.ir3_bytes,v.ir3_byte_count);
        std::memcpy(page+PSOffset,f.ir3_bytes,f.ir3_byte_count);
        if(constants(page,code))n=draw(p,code,rt,done,ib,cap);
    }
    std::fprintf(stderr,"SPX PSO: vs=%d/%zu fs=%d/%zu vpc=%u/%u words=%zu\n",
                 int(vs),v.ir3_byte_count,int(fs),f.ir3_byte_count,
                 p.link.stride_in_vpc,p.link.num_nonpos_var,n);
    nm_air_shader_free(&v);nm_air_shader_free(&f);nm_air_compiler_destroy(compiler);
    return n;
}

#ifdef NM_SPX_GEN6
#include "pm4_a740/ib_writer.hpp"

// Only called from the SPX frontend, after AIR compilation. A PSO of another
// shader shape must never be executable merely because it has the same name.
extern "C" __attribute__((visibility("hidden")))
bool nm_spx_validate_stages(const NmAirCompiledShader *v,const NmAirCompiledShader *f) {
    Pipeline p{};
    return v && f && link(p,*v,*f);
}

namespace nm::pm4 {
// Shared NMCB validation has already checked payload boundaries and generation.
// Match the render-state subset explicitly. Unsupported states produce no IB.
NmEmitStatus emit_gen6(const uint8_t *bytes,const NmCommandBatchHeader &h,
                       const IbLimits &limits,SegmentedBatch &out) {
    out={};
    auto deny=[](const char *reason){
        std::fprintf(stderr,"SPX Gen6 unsupported: %s\n",reason);
        return NM_EMIT_ERR_UNSUPPORTED_FEATURE;
    };
    const auto done=limits.lrz_scratch_va;
    if(h.backend_kind!=NM_BACKEND_XNU_ADRENO || !limits.skip_reloc_tables ||
       !limits.max_segments || limits.max_dwords_per_ib<512 ||
       limits.lrz_scratch_bytes!=Page || (done&4095) || done<0x100000000ull ||
       done>0x200000000ull-Page || limits.oq_scratch_va || h.fence_count)
        return deny("batch contract");
    auto resource=[&](uint64_t va,uint64_t length,uint32_t align,bool write=false) {
        if(!length || va<0x100000000ull || va>=0x200000000ull ||
           va%align || length>0x200000000ull-va || (va<done+Page && va+length>done))return false;
        for(uint32_t j=0;j<h.resource_count;++j) {
            NmResourceDescriptor d{};
            std::memcpy(&d,bytes+h.resources_offset+size_t(j)*sizeof(d),sizeof(d));
            const auto &a=d.gpu_addr;
            if(va>=a.va && va-a.va<=a.size_bytes && length<=a.size_bytes-(va-a.va) &&
               d.layout==NM_LAYOUT_LINEAR && (d.visibility.gpu_access_mask & (write?2:1)))return true;
        }
        return false;
    };
    uint64_t rt=0,vs=0,fs=0,table=0;
    Pipeline p{};
    bool started=false,drawn=false,ended=false;
    const bool log=std::getenv("NM_SPX_TRACE_BATCH")!=nullptr;
    for(uint32_t i=0;i<h.command_count;i++) {
        NmCommandRecord cmd{};
        std::memcpy(&cmd,bytes+h.commands_offset+size_t(i)*sizeof(cmd),sizeof(cmd));
        const uint8_t *payload=bytes+h.payload_offset+cmd.payload_offset;
        auto get=[&](auto &v){if(cmd.payload_bytes<sizeof(v))return false;
            std::memcpy(&v,payload,sizeof(v));return true;};
        const auto *a=cmd.inline_args;
        if(log)std::fprintf(stderr,"SPX NMCB %u op=%u payload=%u refs=%u\n",i,cmd.opcode,cmd.payload_bytes,cmd.resource_count);
        if(cmd.opcode==NM_CMD_NOP)continue;
        if(cmd.opcode==NM_CMD_BARRIER && (!started||ended))continue;
        if(ended || (!started && cmd.opcode!=NM_CMD_BEGIN_PASS))return deny("pass boundaries");
        if(drawn && cmd.opcode!=NM_CMD_END_PASS)return deny("multiple draws");
        switch(cmd.opcode){
        case NM_CMD_BEGIN_PASS:{
            NmRenderPassBeginPayload rp{};
            if(started||!get(rp))return deny("begin");
            const auto &c=rp.colors[0];
            if(log)std::fprintf(stderr,"SPX RT %ux%u pitch=%u fmt=%u layout=%u mode=%u load=%u store=%u samples=%u\n",
                rp.render_width,rp.render_height,c.stride_bytes,c.pixel_format,c.layout,rp.render_mode,c.load_action,c.store_action,rp.sample_count);
            if(rp.color_count!=1||rp.has_depth_stencil||rp.render_mode!=NM_RENDER_MODE_SYSMEM||
               rp.render_width!=Width||rp.render_height!=Height||rp.sample_count!=1||
               c.pixel_format!=NM_FMT_BGRA8_UNORM||c.layout!=NM_LAYOUT_LINEAR||
               c.width!=Width||c.height!=Height||c.stride_bytes!=Pitch||c.size_bytes<Bytes||
               c.load_action!=NM_LOAD_ACTION_LOAD||c.store_action!=NM_STORE_ACTION_STORE||
               !resource(c.va,Bytes,64,true))return deny("linear attachment");
            rt=c.va;started=true;break;
        }
        case NM_CMD_BIND_RENDER_PIPELINE:{
            NmRenderPipelinePayload rp{};
            if(vs || !get(rp)||a[2]||a[3]||a[4])return deny("non-inline PSO");
            if(log)std::fprintf(stderr,"SPX PSO layout regs=%u/%u lens=%u/%u stride=%u pos=%u nonpos=%u outputs=%u reg0=%08x dst=%08x fmt=%u mask=%u samples=%u\n",
                rp.vs_full_regs,rp.fs_full_regs,rp.vs_instrlen,rp.fs_instrlen,rp.vpc_stride,rp.pos_loc,
                rp.num_nonpos_var,rp.vs_out_count,rp.vs_out_reg[0],rp.vs_vpc_dst[0],rp.mrt0_format,rp.color_write_mask,rp.sample_count);
            if(rp.sample_count!=1||rp.blend_enable||rp.color_write_mask!=15||rp.mrt0_format!=NM_FMT_BGRA8_UNORM||
               rp.fill_mode||rp.cull_mode||rp.vs_instrlen!=2||rp.fs_instrlen!=1||
               rp.vs_full_regs!=6||rp.fs_full_regs!=1||rp.vs_half_regs||rp.fs_half_regs||
               rp.vs_branchstack||rp.fs_branchstack||rp.vpc_stride!=8||rp.pos_loc!=4||
               rp.num_nonpos_var!=4||rp.vs_out_count!=2||rp.vfd_vertex_regid!=0||rp.ps_output_regid!=0||
               rp.vs_out_reg[0]!=0x0f0d0f11||rp.vs_vpc_dst[0]!=0x400)return deny("shader linkage");
            if(!resource(rp.vs_va,256,128)||!resource(rp.fs_va,128,128))return deny("shader allocation");
            vs=rp.vs_va;fs=rp.fs_va;
            p.vs_blocks=rp.vs_instrlen;p.ps_blocks=rp.fs_instrlen;
            p.vs_full=rp.vs_full_regs;p.ps_full=rp.fs_full_regs;
            p.vertex_id=rp.vfd_vertex_regid;p.color_id=rp.ps_output_regid;
            auto &l=p.link;
            l.vs_out_count=rp.vs_out_count;l.stride_in_vpc=rp.vpc_stride;
            l.pos_loc=rp.pos_loc;l.psize_loc=rp.psize_loc;l.num_nonpos_var=rp.num_nonpos_var;
            l.primid_loc=255;l.viewid_loc=255;
            l.vs_out_reg[0]=rp.vs_out_reg[0];l.vs_vpc_dst[0]=rp.vs_vpc_dst[0];
            constexpr auto offset=sizeof(rp)+sizeof(NmRenderPipelineMrtExtPayload);
            NmRenderPipelineLinkageExtPayload linkage{};
            if(cmd.payload_bytes<offset+sizeof(linkage))return deny("no VPC extension");
            std::memcpy(&linkage,payload+offset,sizeof(linkage));
            if(linkage.vpc_interp_mode[0]!=0x55||linkage.varmask[0]!=15)return deny("interpolation");
            l.vpc_interp_mode[0]=linkage.vpc_interp_mode[0];l.varmask[0]=linkage.varmask[0];
            break;
        }
        case NM_CMD_SET_GRAPHICS_BINDLESS:
            if(a[0]>1 || !resource(a[1],128,64))return deny("descriptor allocation");
            if(a[0]==0)table=a[1];
            break;
        case NM_CMD_SET_VIEWPORT_SCISSOR:{
            NmViewportScissorPayload v{};
            if(!get(v)||v.origin_x!=0||v.origin_y!=0||v.width!=Width||v.height!=Height||
               v.znear!=0||v.zfar!=1||v.scissor_x||v.scissor_y||v.scissor_w!=Width||
               v.scissor_h!=Height||v.viewport_index||v.viewport_count!=1||v.flags)return deny("viewport");
            break;
        }
        case NM_CMD_SET_DEPTH_STENCIL_STATE:{
            NmDepthStencilPayload ds{};
            if(!get(ds)||ds.depth_test_enable||ds.depth_write_enable||ds.stencil_enable)return deny("depth");
            break;
        }
        case NM_CMD_SET_VERTEX_BUFFERS:{
            NmVertexInputPayload v{};
            if(!get(v)||v.attr_count||v.binding_count)return deny("VFD");
            break;
        }
        case NM_CMD_SET_BLEND_COLOR:break; // PSO requires blending disabled
        case NM_CMD_DRAW_PRIMITIVES:
            if(!table||!vs||!fs||a[0]!=NM_PRIM_TRIANGLE_LIST||a[1]!=(3ull<<32)||a[2]!=1)
                return deny("draw");
            drawn=true;break;
        case NM_CMD_END_PASS:
            if(!drawn)return deny("empty pass");
            ended=true;break;
        default:return deny("opcode");
        }
    }
    if(!ended)return deny("incomplete render pass");
    out.words.resize(512);
    const auto count=draw(p,vs,rt,done,out.words.data(),out.words.size(),fs,table);
    if(!count){out={};return deny("packet budget");}
    out.words.resize(count);
    NmIbSegmentDesc seg{};
    seg.word_count=uint32_t(count);seg.flags=NM_IB_SEG_CONTAINS_RENDER_PASS;
    out.segments.push_back(seg);
    if(log)std::fprintf(stderr,"SPX Gen6 V2 SYSMEM emitted=%zu\n",count);
    return NM_EMIT_OK;
}
} // namespace nm::pm4
#endif

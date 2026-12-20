// SPDX-License-Identifier: BSD-2-Clause-Patent
// Gen6 SYSMEM path. Only Mesa's pinned register definitions are shared with
// pm4-a740. No A7xx restore, binning, GMEM, VSC or privileged register writes.
#include "pm4_a740/mesa_a740_regs.hpp"
#include "air_to_nir/air_to_nir_cabi.h"
#include "descriptor.hpp"
#include "private_mem.hpp"
#include <algorithm>
#include <cmath>
#include "native_metal/command_batch.h"
#include <array>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#if defined(__APPLE__) && defined(NM_SPX_GEN6)
#include <os/log.h>
#include <atomic>
#endif

namespace {
constexpr uint32_t Width=256, Height=128, Pitch=Width*4, Bytes=Pitch*Height;
constexpr size_t Page=4096, PSOffset=256, Table=512, XY=1024, Color=1152;
constexpr uint32_t Invalid=0xfc;
constexpr uint32_t lo(uint64_t x) { return uint32_t(x); }
constexpr uint32_t hi(uint64_t x) { return uint32_t(x>>32); }

// Gen6 initial texture instructions have different field widths from A7xx.
// A prefetch is part of the shader, never an optional draw optimization.
template<class T>
bool valid_prefetch_cmd(const T &c,unsigned cmd) {
    return c.src<=127&&c.samp_id<16&&c.tex_id<32&&c.dst<64&&c.wrmask&&c.wrmask<=15&&
           c.half_precision<=1&&c.bindless==1&&c.samp_bindless_id<256&&c.tex_bindless_id<256&&
           cmd>=TEX_PREFETCH_SAM&&cmd<=TEX_PREFETCH_GATHER4A;
}
struct Pipeline {
    struct Mrt {
        uint32_t regid=Invalid;
        bool half=false;
        uint32_t mask=15;
        bool blend=false;
        adreno_rb_blend_factor src_rgb=FACTOR_ONE,dst_rgb=FACTOR_ZERO;
        adreno_rb_blend_factor src_a=FACTOR_ONE,dst_a=FACTOR_ZERO;
        a3xx_rb_blend_opcode rgb_op=BLEND_DST_PLUS_SRC,a_op=BLEND_DST_PLUS_SRC;
    };
    NmAirVsFsLinkage link{};
    uint32_t vs_full, ps_full, vertex_id;
    uint32_t vs_blocks, ps_blocks;
    uint32_t vs_const=8,ps_const=0,vs_branch=0,ps_branch=0;
    uint32_t ij[7]={Invalid,Invalid,Invalid,Invalid,Invalid,Invalid,Invalid};
    uint32_t coord_mask=0,xy=Invalid,zw=Invalid;
    bool wide=true,pixlod=false,quad=false;
    uint64_t fragment_table=0;
    uint64_t tables[4]{};
    uint32_t instance_id=Invalid;
    uint32_t dpOffset=0,dpWords=0;
    uint32_t mrt_count=1;
    Mrt mrts[4]{};
    uint8_t fetch_mask=0;
    uint32_t face_regid=Invalid;
    bool fs_dual_src=false,blend_dual_src=false;
    uint32_t src1_regid=Invalid;
    bool src1_half=false;
    uint32_t depth_regid=Invalid;
    uint32_t cull_mode=NM_CULL_NONE;
    bool poly_offset=false;
    float depth_bias=0.f,slope_scale=0.f,depth_bias_clamp=0.f;
    bool depth_clip_clamp=false,neg1_to_1=false,vp_xform_disable=false,wireframe=false;
    uint32_t clip_mask=0,clip0_loc=255,clip1_loc=255;
    uint32_t blend_color[4]{0,0,0,0};
    bool frontCW=false,lateZ=false,eoq=false;
    NmFsPrefetchPayload prefetch{};
    spx680::Scratch vsScratch{}, psScratch{};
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
    p.vertex_id=vs.vs_vertex_id_regid;
    p.mrt_count=1;p.mrts[0]={};p.mrts[0].regid=fs.fs_mrt_regid[0];p.mrts[0].half=false;
    p.vs_blocks=vs.instrlen_blocks;p.ps_blocks=fs.instrlen_blocks;
    return true;
}

void program(Stream &s,const Pipeline &p,uint64_t code,uint64_t frag,uint64_t descriptors){
    const auto &l=p.link;
    const bool vary=l.num_nonpos_var!=0;
    const auto wave=p.wide?THREAD128:THREAD64;
    s.reg(A6XX_SP_MODE_CNTL(.constant_demotion_enable=true,.isammode=ISAMMODE_GL));
    s.reg(SP_UPDATE_CNTL(A6XX,.vs_state=true,.hs_state=true,.ds_state=true,.gs_state=true,
                         .fs_state=true,.gfx_uav=true));
    s.reg(SP_VS_CONST_CONFIG(A6XX,.constlen=p.vs_const,.enabled=true));
    s.reg(SP_HS_CONST_CONFIG(A6XX));s.reg(SP_DS_CONST_CONFIG(A6XX));s.reg(SP_GS_CONST_CONFIG(A6XX));
    s.reg(SP_PS_CONST_CONFIG(A6XX,.constlen=p.ps_const,.enabled=true));
    const uint64_t vsTbl=p.tables[0]?p.tables[0]:descriptors;
    const uint64_t fsTbl1=p.tables[1]?p.tables[1]:p.fragment_table;
    const bool hasFsTbl=(fsTbl1!=0||p.tables[2]!=0||p.tables[3]!=0);
    s.reg(A6XX_SP_VS_CONFIG(.bindless_tex=vsTbl!=0,.bindless_samp=vsTbl!=0,.bindless_ubo=vsTbl!=0,.enabled=true));
    s.reg(A6XX_SP_HS_CONFIG());s.reg(A6XX_SP_DS_CONFIG());s.reg(A6XX_SP_GS_CONFIG());
    uint32_t ps_ntex=0;
    for(unsigned i=0;i<4;++i)if(p.fetch_mask&(1u<<i))ps_ntex=i+1u;
    s.reg(A6XX_SP_PS_CONFIG(.bindless_tex=hasFsTbl,
                               .bindless_samp=hasFsTbl,
                               .bindless_ubo=hasFsTbl,.enabled=true,.ntex=ps_ntex));
    s.reg(SP_GFX_USIZE(A6XX));
    s.reg(A6XX_SP_VS_CNTL_0(.fullregfootprint=p.vs_full,.branchstack=p.vs_branch,.mergedregs=true));
    s.reg(A6XX_SP_VS_INSTR_SIZE(p.vs_blocks));
    s.reg(A6XX_SP_VS_PROGRAM_COUNTER_OFFSET());
    s.address(REG_A6XX_SP_VS_BASE,code);
    const auto &vsp=p.vsScratch;
    s.reg(A6XX_SP_VS_PVT_MEM_PARAM(.memsizeperitem=vsp.item));
    if(vsp.va)s.address(REG_A6XX_SP_VS_PVT_MEM_BASE,vsp.va);
    s.reg(A6XX_SP_VS_PVT_MEM_SIZE(.totalpvtmemsize=vsp.perSP,.perwavememlayout=vsp.wave));
    s.reg(A6XX_SP_VS_PVT_MEM_STACK_OFFSET(.offset=vsp.perSP));
    s.reg(A6XX_SP_PS_CNTL_0(.fullregfootprint=p.ps_full,.branchstack=p.ps_branch,.threadsize=wave,
                            .varying=vary,.lodpixmask=p.quad,.inoutregoverlap=true,.pixlodenable=p.pixlod,.mergedregs=true));
    s.reg(A6XX_SP_PS_INSTR_SIZE(p.ps_blocks));
    s.reg(A6XX_SP_PS_PROGRAM_COUNTER_OFFSET());
    s.address(REG_A6XX_SP_PS_BASE,frag);
    const auto &psp=p.psScratch;
    s.reg(A6XX_SP_PS_PVT_MEM_PARAM(.memsizeperitem=psp.item));
    if(psp.va)s.address(REG_A6XX_SP_PS_PVT_MEM_BASE,psp.va);
    s.reg(A6XX_SP_PS_PVT_MEM_SIZE(.totalpvtmemsize=psp.perSP,.perwavememlayout=psp.wave));
    s.reg(A6XX_SP_PS_PVT_MEM_STACK_OFFSET(.offset=psp.perSP));
    const auto &pf=p.prefetch;
    const auto ctl=A6XX_SP_PS_INITIAL_TEX_LOAD_CNTL(.count=pf.count,
        .ij_write_disable=p.ij[0]==Invalid,.endofquad=p.eoq||bool(pf.end_of_quad));
    s.word(pm4_pkt4_hdr(ctl.reg,1+pf.count));s.word(lo(ctl.value));
    for(unsigned i=0;i<pf.count;++i){
        const auto &c=pf.cmds[i];
        s.word(lo(SP_PS_INITIAL_TEX_LOAD_CMD(A6XX,i,.src=c.src,.samp_id=c.samp_id,
            .tex_id=c.tex_id,.dst=c.dst,.wrmask=c.wrmask,.half=bool(c.half_precision),
            .bindless=true,.cmd=static_cast<a6xx_tex_prefetch_cmd>(c.cmd)).value));
    }
    if(pf.count){
        s.word(pm4_pkt4_hdr(REG_A6XX_SP_PS_INITIAL_TEX_INDEX_CMD(0),pf.count));
        for(unsigned i=0;i<pf.count;++i){
            const auto &c=pf.cmds[i];
            s.word(lo(A6XX_SP_PS_INITIAL_TEX_INDEX_CMD(i,.samp_id=c.samp_bindless_id,
                .tex_id=c.tex_bindless_id).value));
        }
    }
    s.reg(A6XX_VFD_MODE_CNTL(.vertex=true,.instance=true));
    s.reg(A6XX_VFD_CNTL_0());
    s.reg(A6XX_VFD_CNTL_1(.regid4vtx=p.vertex_id,.regid4inst=p.instance_id,.regid4primid=Invalid,.regid4viewid=Invalid));
    s.reg(A6XX_VFD_CNTL_2(.regid_hsrelpatchid=Invalid,.regid_invocationid=Invalid));
    s.reg(A6XX_VFD_CNTL_3(.regid_dsprimid=Invalid,.regid_dsrelpatchid=Invalid,.regid_tessx=Invalid,.regid_tessy=Invalid));
    s.reg(A6XX_VFD_CNTL_4(.regid_dsviewid=Invalid));
    s.reg(A6XX_VFD_CNTL_5(.regid_gsheader=Invalid,.regid_gsviewid=Invalid));
    s.reg(A6XX_VFD_CNTL_6());
    for(int i=0;i<32;i++)s.reg(A6XX_VFD_VERTEX_BUFFER_SIZE(i,0));
    s.reg(A6XX_VFD_INSTANCE_START_OFFSET(0));s.reg(A6XX_VFD_INDEX_OFFSET(0));
    s.reg(A6XX_SP_VS_OUTPUT_CNTL(.out=l.vs_out_count));
    for(unsigned i=0;i<(l.vs_out_count+1)/2;i++)s.reg(A6XX_SP_VS_OUTPUT_REG(i,.dword=l.vs_out_reg[i]));
    for(unsigned i=0;i<(l.vs_out_count+3)/4;i++)s.reg(A6XX_SP_VS_VPC_DEST_REG(i,.dword=l.vs_vpc_dst[i]));
    // PSIZE occupies an extra VPC component even for triangle draws.
    // Both the primitive controller and the VPC must see that export.
    s.reg(PC_VS_CNTL(A6XX,.stride_in_vpc=l.stride_in_vpc,.psize=l.psize_loc!=255u,.clip_mask=p.clip_mask));
    s.reg(PC_PS_CNTL(A6XX));
    s.reg(VPC_VS_CNTL(A6XX,.stride_in_vpc=l.stride_in_vpc,.positionloc=l.pos_loc,.psizeloc=l.psize_loc));
    s.reg(VPC_VS_CLIP_CULL_CNTL(A6XX,.clip_mask=p.clip_mask,.clip_dist_03_loc=p.clip0_loc,.clip_dist_47_loc=p.clip1_loc));
    s.reg(VPC_VS_CLIP_CULL_CNTL_V2(A6XX,.clip_mask=p.clip_mask,.clip_dist_03_loc=p.clip0_loc,.clip_dist_47_loc=p.clip1_loc));
    s.reg(VPC_VS_SIV_CNTL(A6XX,.layerloc=255,.viewloc=255,.shadingrateloc=255));
    s.reg(VPC_VS_SIV_CNTL_V2(A6XX,.layerloc=255,.viewloc=255,.shadingrateloc=255));
    s.reg(GRAS_CL_VS_CLIP_CULL_DISTANCE(A6XX,.clip_mask=p.clip_mask,.cull_mask=0u));s.reg(GRAS_SU_VS_SIV_CNTL(A6XX));
    s.reg(VPC_PS_CNTL(A6XX,.numnonposvar=l.num_nonpos_var,.primidloc=l.primid_loc,
                      .varying=vary,.viewidloc=l.viewid_loc));
    for(int i=0;i<4;i++)s.reg(VPC_VARYING_LM_TRANSFER_CNTL_DISABLE(A6XX,i,~l.varmask[i]));
    for(int i=0;i<8;i++){
        s.reg(VPC_VARYING_INTERP_MODE_MODE(A6XX,i,l.vpc_interp_mode[i]));
        s.reg(VPC_VARYING_REPLACE_MODE_MODE(A6XX,i,l.vpc_ps_repl_mode[i]));
    }
    s.reg(SP_LB_PARAM_LIMIT(A6XX,.primallocthreshold=7u));
    s.reg(SP_REG_PROG_ID_0(A6XX,.faceregid=p.face_regid,.sampleid=Invalid,.samplemask=Invalid,.centerrhw=p.ij[3]));
    s.reg(SP_REG_PROG_ID_1(A6XX,.ij_persp_pixel=p.ij[0],.ij_linear_pixel=p.ij[4],
                          .ij_persp_centroid=p.ij[2],.ij_linear_centroid=p.ij[5]));
    s.reg(SP_REG_PROG_ID_2(A6XX,.ij_persp_sample=p.ij[1],.ij_linear_sample=p.ij[6],
                          .xycoordregid=p.xy,.zwcoordregid=p.zw));
    s.reg(SP_REG_PROG_ID_3(A6XX,.linelengthregid=Invalid,.foveationqualityregid=Invalid));
    s.reg(SP_PS_WAVE_CNTL(A6XX,.threadsize=wave,.varyings=vary));
    const bool needW = p.coord_mask || p.ij[3]!=Invalid;
    const bool faceness = p.face_regid!=Invalid;
    s.reg(GRAS_CL_INTERP_CNTL(A6XX,.ij_persp_pixel=p.ij[0]!=Invalid,.ij_persp_centroid=p.ij[2]!=Invalid,.ij_persp_sample=p.ij[1]!=Invalid,
        .ij_linear_pixel=p.ij[4]!=Invalid||needW,.ij_linear_centroid=p.ij[5]!=Invalid,.ij_linear_sample=p.ij[6]!=Invalid,
        .coord_mask=p.coord_mask,.faceness=faceness,.centerrhw=p.ij[3]!=Invalid));
    s.reg(A6XX_RB_INTERP_CNTL(.ij_persp_pixel=p.ij[0]!=Invalid,.ij_persp_centroid=p.ij[2]!=Invalid,.ij_persp_sample=p.ij[1]!=Invalid,
        .ij_linear_pixel=p.ij[4]!=Invalid||needW,.ij_linear_centroid=p.ij[5]!=Invalid,.ij_linear_sample=p.ij[6]!=Invalid,
        .coord_mask=p.coord_mask,.interp_en=vary));
    s.reg(A6XX_RB_PS_INPUT_CNTL(.faceness=faceness,.centerrhw=p.ij[3]!=Invalid));s.reg(A6XX_RB_PS_SAMPLEFREQ_CNTL());
    s.reg(GRAS_LRZ_PS_INPUT_CNTL(A6XX));s.reg(A6XX_GRAS_LRZ_PS_SAMPLEFREQ_CNTL());
    s.reg(A6XX_SP_PS_OUTPUT_CNTL(.dual_color_in_enable=p.fs_dual_src,.depth_regid=p.depth_regid,.sampmask_regid=Invalid,.stencilref_regid=Invalid));
    uint32_t out_mask=0;
    for(unsigned i=0;i<8;i++){
        if(i<p.mrt_count && i<4 && p.mrts[i].regid!=Invalid){
            s.reg(A6XX_SP_PS_OUTPUT_REG(i,.regid=p.mrts[i].regid,.half_precision=p.mrts[i].half));
            out_mask|=(0xfu<<(4u*i));
        }else if(i==1 && p.fs_dual_src && p.src1_regid!=Invalid){
            s.reg(A6XX_SP_PS_OUTPUT_REG(i,.regid=p.src1_regid,.half_precision=p.src1_half));
            out_mask|=(0xfu<<4u);
        }else{
            s.reg(A6XX_SP_PS_OUTPUT_REG(i,.regid=Invalid));
        }
    }
    s.reg(A6XX_RB_PS_OUTPUT_CNTL(.dual_color_in_enable=p.fs_dual_src,.frag_writes_z=(p.depth_regid!=Invalid)));
    s.reg(A6XX_RB_PS_MRT_CNTL(.mrt=p.mrt_count));
    s.reg(A6XX_SP_PS_MRT_CNTL(.mrt=p.mrt_count));
    // This mask describes the shader export, not the framebuffer write
    // mask. In particular an RGB-only target may still blend by src alpha.
    s.reg(A6XX_SP_PS_OUTPUT_MASK(.dword=out_mask));s.reg(A6XX_RB_PS_OUTPUT_MASK(.dword=out_mask));
    unsigned dirty=0;
    for(unsigned set=0;set<4;set++){
        uint64_t table=(set==0)?vsTbl:(set==1?fsTbl1:p.tables[set]);
        if(!table)continue;
        table|=BINDLESS_DESCRIPTOR_64B;
        s.address(REG_A6XX_SP_GFX_BINDLESS_BASE(set),table);
        s.address(REG_A6XX_HLSQ_BINDLESS_BASE(set),table);
        dirty|=1u<<set;
    }
    s.reg(SP_UPDATE_CNTL(A6XX,.gfx_bindless=dirty));
    s.cmd(CP_LOAD_STATE6_GEOM,{lo(CP_LOAD_STATE6_0(.state_type=ST6_SHADER,.state_src=SS6_INDIRECT,
          .state_block=SB6_VS_SHADER,.num_unit=std::min(p.vs_blocks,spx680::InstructionCache)).value),lo(code),hi(code)});
    s.cmd(CP_LOAD_STATE6_FRAG,{lo(CP_LOAD_STATE6_0(.state_type=ST6_SHADER,.state_src=SS6_INDIRECT,
          .state_block=SB6_FS_SHADER,.num_unit=std::min(p.ps_blocks,spx680::InstructionCache)).value),lo(frag),hi(frag)});
}

// Render view, shared by the attachment validator, MRT state, copies and clears.
// Byte width is always the physical representation, not the Metal enum number.
struct RenderFormat {
    a6xx_format hw;
    a3xx_color_swap swap;
    unsigned bytes;
    bool srgb;
    unsigned channels=15;
    bool integer=false;
    bool is_signed=false;
    a6xx_2d_ifmt ifmt=R2D_UNORM8;
};
constexpr RenderFormat render_format(uint32_t f) {
    switch(f){
    // 1 Bpp
    case NM_FMT_A8_UNORM:return {FMT6_A8_UNORM,WZYX,1,false,15,false,false,R2D_UNORM8};
    case NM_FMT_R8_UNORM:return {FMT6_8_UNORM,WZYX,1,false,1,false,false,R2D_UNORM8};
    case NM_FMT_R8_UNORM_SRGB:return {FMT6_8_UNORM,WZYX,1,true,1,false,false,R2D_UNORM8_SRGB};
    case NM_FMT_R8_SNORM:return {FMT6_8_SNORM,WZYX,1,false,1,false,true,R2D_UNORM8};
    case NM_FMT_R8_UINT:return {FMT6_8_UINT,WZYX,1,false,1,true,false,R2D_INT8};
    case NM_FMT_R8_SINT:return {FMT6_8_SINT,WZYX,1,false,1,true,true,R2D_INT8};
    // 2 Bpp
    case NM_FMT_RG8_UNORM:return {FMT6_8_8_UNORM,WZYX,2,false,3,false,false,R2D_UNORM8};
    case NM_FMT_RG8_UNORM_SRGB:return {FMT6_8_8_UNORM,WZYX,2,true,3,false,false,R2D_UNORM8_SRGB};
    case NM_FMT_RG8_SNORM:return {FMT6_8_8_SNORM,WZYX,2,false,3,false,true,R2D_UNORM8};
    case NM_FMT_RG8_UINT:return {FMT6_8_8_UINT,WZYX,2,false,3,true,false,R2D_INT8};
    case NM_FMT_RG8_SINT:return {FMT6_8_8_SINT,WZYX,2,false,3,true,true,R2D_INT8};
    case NM_FMT_R16_UNORM:return {FMT6_16_UNORM,WZYX,2,false,1,false,false,R2D_FLOAT32};
    case NM_FMT_R16_SNORM:return {FMT6_16_SNORM,WZYX,2,false,1,false,true,R2D_FLOAT32};
    case NM_FMT_R16_FLOAT:return {FMT6_16_FLOAT,WZYX,2,false,1,false,false,R2D_FLOAT16};
    case NM_FMT_R16_UINT:return {FMT6_16_UINT,WZYX,2,false,1,true,false,R2D_INT16};
    case NM_FMT_R16_SINT:return {FMT6_16_SINT,WZYX,2,false,1,true,true,R2D_INT16};
    // 4 Bpp
    case NM_FMT_RGBA8_UNORM:return {FMT6_8_8_8_8_UNORM,WZYX,4,false,15,false,false,R2D_UNORM8};
    case NM_FMT_BGRA8_UNORM:return {FMT6_8_8_8_8_UNORM,WXYZ,4,false,15,false,false,R2D_UNORM8};
    case NM_FMT_RGBA8_UNORM_SRGB:return {FMT6_8_8_8_8_UNORM,WZYX,4,true,15,false,false,R2D_UNORM8_SRGB};
    case NM_FMT_BGRA8_UNORM_SRGB:return {FMT6_8_8_8_8_UNORM,WXYZ,4,true,15,false,false,R2D_UNORM8_SRGB};
    case NM_FMT_RGBA8_SNORM:return {FMT6_8_8_8_8_SNORM,WZYX,4,false,15,false,true,R2D_UNORM8};
    case NM_FMT_RGBA8_UINT:return {FMT6_8_8_8_8_UINT,WZYX,4,false,15,true,false,R2D_INT8};
    case NM_FMT_RGBA8_SINT:return {FMT6_8_8_8_8_SINT,WZYX,4,false,15,true,true,R2D_INT8};
    case NM_FMT_RGB10A2_UNORM:return {FMT6_10_10_10_2_UNORM_DEST,WZYX,4,false,15,false,false,R2D_FLOAT16};
    case NM_FMT_BGR10A2_UNORM:return {FMT6_10_10_10_2_UNORM_DEST,WXYZ,4,false,15,false,false,R2D_FLOAT16};
    case NM_FMT_RGB10A2_UINT:return {FMT6_10_10_10_2_UINT,WZYX,4,false,15,true,false,R2D_INT16};
    case NM_FMT_RG11B10_FLOAT:return {FMT6_11_11_10_FLOAT,WZYX,4,false,7,false,false,R2D_FLOAT16};
    case NM_FMT_RG16_UNORM:return {FMT6_16_16_UNORM,WZYX,4,false,3,false,false,R2D_FLOAT32};
    case NM_FMT_RG16_SNORM:return {FMT6_16_16_SNORM,WZYX,4,false,3,false,true,R2D_FLOAT32};
    case NM_FMT_RG16_FLOAT:return {FMT6_16_16_FLOAT,WZYX,4,false,3,false,false,R2D_FLOAT16};
    case NM_FMT_RG16_UINT:return {FMT6_16_16_UINT,WZYX,4,false,3,true,false,R2D_INT16};
    case NM_FMT_RG16_SINT:return {FMT6_16_16_SINT,WZYX,4,false,3,true,true,R2D_INT16};
    case NM_FMT_R32_FLOAT:return {FMT6_32_FLOAT,WZYX,4,false,1,false,false,R2D_FLOAT32};
    case NM_FMT_R32_UINT:return {FMT6_32_UINT,WZYX,4,false,1,true,false,R2D_INT32};
    case NM_FMT_R32_SINT:return {FMT6_32_SINT,WZYX,4,false,1,true,true,R2D_INT32};
    // 8 Bpp
    case NM_FMT_RGBA16_UNORM:return {FMT6_16_16_16_16_UNORM,WZYX,8,false,15,false,false,R2D_FLOAT32};
    case NM_FMT_RGBA16_SNORM:return {FMT6_16_16_16_16_SNORM,WZYX,8,false,15,false,true,R2D_FLOAT32};
    case NM_FMT_RGBA16_FLOAT:return {FMT6_16_16_16_16_FLOAT,WZYX,8,false,15,false,false,R2D_FLOAT16};
    case NM_FMT_RGBA16_UINT:return {FMT6_16_16_16_16_UINT,WZYX,8,false,15,true,false,R2D_INT16};
    case NM_FMT_RGBA16_SINT:return {FMT6_16_16_16_16_SINT,WZYX,8,false,15,true,true,R2D_INT16};
    case NM_FMT_RG32_FLOAT:return {FMT6_32_32_FLOAT,WZYX,8,false,3,false,false,R2D_FLOAT32};
    case NM_FMT_RG32_UINT:return {FMT6_32_32_UINT,WZYX,8,false,3,true,false,R2D_INT32};
    case NM_FMT_RG32_SINT:return {FMT6_32_32_SINT,WZYX,8,false,3,true,true,R2D_INT32};
    // 16 Bpp
    case NM_FMT_RGBA32_FLOAT:return {FMT6_32_32_32_32_FLOAT,WZYX,16,false,15,false,false,R2D_FLOAT32};
    case NM_FMT_RGBA32_UINT:return {FMT6_32_32_32_32_UINT,WZYX,16,false,15,true,false,R2D_INT32};
    case NM_FMT_RGBA32_SINT:return {FMT6_32_32_32_32_SINT,WZYX,16,false,15,true,true,R2D_INT32};
    default:return {FMT6_NONE,WZYX,0,false};
    }
}
struct Frame {
    struct ColorTarget {
        uint64_t va=0;
        uint32_t pitch=0,format=NM_FMT_NONE;
    };
    uint32_t width=Width,height=Height,pitch=Pitch;
    uint32_t format=NM_FMT_BGRA8_UNORM;
    uint32_t color_count=1;
    ColorTarget colors[4]{};
};
void framebuffer(Stream &s,uint64_t target,Frame fb={},Pipeline p={}) {
    if(fb.color_count==1 && fb.colors[0].va==0 && target!=0){
        fb.colors[0]={target,fb.pitch,fb.format};
    }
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
    s.reg(GRAS_SC_CNTL(A6XX,.single_prim_mode=p.fetch_mask?FLUSH_PER_OVERLAP_AND_OVERWRITE:NO_FLUSH,.ccusinglecachelinesize=2));
    s.reg(GRAS_MODE_CNTL(A6XX,.dword=2));
    s.reg(A6XX_RB_MODE_CNTL(.dword=0x10));
    s.reg(A6XX_RB_WINDOW_OFFSET());s.reg(A6XX_RB_RESOLVE_WINDOW_OFFSET());
    s.reg(SP_WINDOW_OFFSET(A6XX));s.reg(A6XX_TPL1_WINDOW_OFFSET());
    s.reg(GRAS_CL_ARRAY_SIZE(A6XX,0));
    s.reg(GRAS_SC_SCREEN_SCISSOR_CNTL(A6XX));
    s.reg(GRAS_SC_WINDOW_SCISSOR_TL(A6XX,.x=0,.y=0));
    s.reg(GRAS_SC_WINDOW_SCISSOR_BR(A6XX,.x=fb.width-1,.y=fb.height-1));
    s.reg(GRAS_SC_SCREEN_SCISSOR_TL(A6XX,0,.x=0,.y=0));
    s.reg(GRAS_SC_SCREEN_SCISSOR_BR(A6XX,0,.x=fb.width-1,.y=fb.height-1));
    s.reg(GRAS_SC_VIEWPORT_SCISSOR_TL(A6XX,0,.x=0,.y=0));
    s.reg(GRAS_SC_VIEWPORT_SCISSOR_BR(A6XX,0,.x=fb.width-1,.y=fb.height-1));
    s.reg(GRAS_CL_VIEWPORT_XOFFSET(A6XX,0,.gras_cl_viewport_xoffset=(fb.width*.5f)));
    s.reg(GRAS_CL_VIEWPORT_XSCALE(A6XX,0,.gras_cl_viewport_xscale=(fb.width*.5f)));
    s.reg(GRAS_CL_VIEWPORT_YOFFSET(A6XX,0,.gras_cl_viewport_yoffset=(fb.height*.5f)));
    s.reg(GRAS_CL_VIEWPORT_YSCALE(A6XX,0,.gras_cl_viewport_yscale=-(fb.height*.5f)));
    s.reg(GRAS_CL_VIEWPORT_ZOFFSET(A6XX,0,.gras_cl_viewport_zoffset=0.0f));
    s.reg(GRAS_CL_VIEWPORT_ZSCALE(A6XX,0,.gras_cl_viewport_zscale=1.0f));
    s.reg(GRAS_CL_VIEWPORT_ZCLAMP_MIN(A6XX,0,0.0f));s.reg(GRAS_CL_VIEWPORT_ZCLAMP_MAX(A6XX,0,1.0f));
    s.reg(RB_VIEWPORT_ZCLAMP_MIN(A6XX,0.0f));s.reg(RB_VIEWPORT_ZCLAMP_MAX(A6XX,1.0f));
    s.reg(GRAS_CL_GUARDBAND_CLIP_ADJ(A6XX,.horz=255,.vert=255));
    s.reg(GRAS_CL_CNTL(A6XX,.clip_disable=p.vp_xform_disable,
                       .znear_clip_disable=(p.depth_clip_clamp||p.vp_xform_disable),
                       .zfar_clip_disable=(p.depth_clip_clamp||p.vp_xform_disable),
                       .z_clamp_enable=!p.vp_xform_disable,.zero_gb_scale_z=!p.neg1_to_1,
                       .vp_clip_code_ignore=true,.vp_xform_disable=p.vp_xform_disable,
                       .persp_division_disable=p.vp_xform_disable));
    s.reg(GRAS_SU_POLY_OFFSET_SCALE(A6XX,.gras_su_poly_offset_scale=p.slope_scale));
    s.reg(GRAS_SU_POLY_OFFSET_OFFSET(A6XX,.gras_su_poly_offset_offset=p.depth_bias));
    s.reg(GRAS_SU_POLY_OFFSET_OFFSET_CLAMP(A6XX,.gras_su_poly_offset_offset_clamp=p.depth_bias_clamp));
    s.reg(GRAS_SU_POINT_MINMAX(A6XX,.min=0.0625f,.max=4092.0f));
    s.reg(GRAS_SU_POINT_SIZE(A6XX,.gras_su_point_size=1.0f));
    s.reg(GRAS_SU_CNTL(A6XX,.cull_front=(p.cull_mode==NM_CULL_FRONT),
                       .cull_back=(p.cull_mode==NM_CULL_BACK),
                       .front_cw=p.frontCW,.linehalfwidth=0.5f,.poly_offset=p.poly_offset));
    s.reg(PC_CNTL(A6XX));
    s.reg(PC_STEREO_RENDERING_CNTL(A6XX));s.reg(A6XX_VFD_STEREO_RENDERING_CNTL());
    s.reg(VPC_RAST_STREAM_CNTL(A6XX));s.reg(VPC_SO_CNTL(A6XX));
    s.reg(VPC_SO_OVERRIDE(A6XX,true));
    const auto polyMode=p.wireframe?POLYMODE6_LINES:POLYMODE6_TRIANGLES;
    s.reg(VPC_RAST_CNTL(A6XX,polyMode));
    s.reg(PC_DGEN_RAST_CNTL(A6XX,polyMode));
    s.reg(A6XX_RB_DEPTH_CNTL());s.reg(A6XX_RB_STENCIL_CNTL());s.reg(GRAS_SU_DEPTH_CNTL(A6XX));
    s.reg(A6XX_RB_LRZ_CNTL());s.reg(GRAS_LRZ_CNTL(A6XX));const auto zmode=p.lateZ?A6XX_LATE_Z:A6XX_EARLY_Z;
    s.reg(A6XX_RB_DEPTH_PLANE_CNTL(.z_mode=zmode));
    s.reg(GRAS_SU_DEPTH_PLANE_CNTL(A6XX,.z_mode=zmode));
    s.reg(A6XX_TPL1_RAS_MSAA_CNTL());s.reg(A6XX_TPL1_DEST_MSAA_CNTL(.msaa_disable=true));
    s.reg(GRAS_SC_RAS_MSAA_CNTL(A6XX));s.reg(GRAS_SC_DEST_MSAA_CNTL(A6XX,.msaa_disable=true));
    s.reg(A6XX_RB_RAS_MSAA_CNTL());s.reg(A6XX_RB_DEST_MSAA_CNTL(.msaa_disable=true));
    s.reg(A6XX_RB_MSAA_SAMPLE_POS_CNTL());s.reg(GRAS_SC_MSAA_SAMPLE_POS_CNTL(A6XX));
    s.reg(A6XX_RB_DITHER_CNTL());
    uint32_t blend_mask=0;
    bool srgb[4]{};
    for(unsigned i=0;i<4;++i){
        if(i<fb.color_count && fb.colors[i].va){
            const auto col=render_format(fb.colors[i].format);
            srgb[i]=col.srgb;
            if(i<p.mrt_count && p.mrts[i].blend)blend_mask|=(1u<<i);
        }
    }
    s.word(pm4_pkt4_hdr(REG_A6XX_RB_BLEND_CONSTANT_RED_FP32,4));
    for(uint32_t w:p.blend_color)s.word(w);
    s.reg(SP_BLEND_CNTL(A6XX,.enable_blend=blend_mask,.independent_blend_en=true,.dual_color_in_enable=p.blend_dual_src));
    s.reg(A6XX_RB_BLEND_CNTL(.blend_reads_dest=blend_mask,.independent_blend=true,.dual_color_in_enable=p.blend_dual_src,.sample_mask=0xffff));
    s.reg(A6XX_RB_SRGB_CNTL(.srgb_mrt0=srgb[0],.srgb_mrt1=srgb[1],.srgb_mrt2=srgb[2],.srgb_mrt3=srgb[3]));
    s.reg(A6XX_SP_SRGB_CNTL(.srgb_mrt0=srgb[0],.srgb_mrt1=srgb[1],.srgb_mrt2=srgb[2],.srgb_mrt3=srgb[3]));
    s.reg(GRAS_LRZ_MRT_BUFFER_INFO_0(A6XX,.color_format=fb.colors[0].va?render_format(fb.colors[0].format).hw:FMT6_NONE));
    for(unsigned i=0;i<4;++i){
        if(i<fb.color_count && fb.colors[i].va){
            const auto &ct=fb.colors[i];
            const auto col=render_format(ct.format);
            const auto m=i<p.mrt_count?p.mrts[i]:Pipeline::Mrt{};
            s.reg(RB_MRT_BUF_INFO(A6XX,i,.color_format=col.hw,.color_tile_mode=TILE6_LINEAR,.color_swap=col.swap));
            s.reg(A6XX_RB_MRT_PITCH(i,.rb_mrt_pitch=ct.pitch));
            s.reg(A6XX_RB_MRT_ARRAY_PITCH(i,.rb_mrt_array_pitch=((ct.pitch*fb.height+4095u)&~4095u)));
            s.address(REG_A6XX_RB_MRT_BASE(i),ct.va);
            s.reg(A6XX_RB_MRT_BASE_GMEM(i,.dword=0));
            s.reg(A6XX_SP_PS_MRT_REG(i,.color_format=col.hw));
            s.reg(A6XX_RB_MRT_CONTROL(i,.color_blend_en=m.blend,.alpha_blend_en=m.blend,.component_enable=(m.mask&col.channels)));
            s.reg(A6XX_RB_MRT_BLEND_CONTROL(i,.rgb_src_factor=m.src_rgb,.rgb_blend_opcode=m.rgb_op,
                .rgb_dest_factor=m.dst_rgb,.alpha_src_factor=m.src_a,.alpha_blend_opcode=m.a_op,.alpha_dest_factor=m.dst_a));
        }else{
            s.reg(A6XX_RB_MRT_CONTROL(i));s.reg(RB_MRT_BUF_INFO(A6XX,i));s.reg(A6XX_SP_PS_MRT_REG(i));
        }
    }
    for(int i=4;i<8;++i) {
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
    if (!v || !f || !v->ir3_bytes || !f->ir3_bytes)return false;
    const auto &a=v->reflection; const auto &b=f->reflection;
    if(std::getenv("NM_SPX_TRACE_BATCH")){
        for(auto sh:{v,f}){
            const auto &r=sh->reflection;
            std::fprintf(stderr,"Gen6 reflection stage=%u flags=%x ir3=%zu blocks=%u reg=%u/%u const=%u private=%u shared=%u attr=%u mrt=%u fetch=%u prefetch=%u imm=%u data=%u uav=%u branch=%u bindings=%u\n",
                r.stage,r.flags,sh->ir3_byte_count,r.instrlen_blocks,r.full_reg_footprint,
                r.half_reg_footprint,r.constlen_vec4s,r.pvtmem_size_bytes,r.shared_size_bytes,
                r.attr_in,r.fs_mrt_written_mask,r.fb_fetch_mask,r.num_sampler_prefetch,
                r.imm_word_count,r.constant_data_size,r.num_uavs,r.branchstack,r.binding_count);
            for(unsigned i=0;r.bindings&&i<r.binding_count&&i<48;i++){
                const auto &bnd=r.bindings[i];
                std::fprintf(stderr,"Gen6 reflection binding kind=%u set=%u slot=%u access=%u dimension=%u array=%u index=%u\n",
                    bnd.kind,bnd.desc_set,bnd.desc_slot,bnd.access,bnd.tex_dim,bnd.tex_array,bnd.metal_index);
            }
        }
    }
    auto deny=[&](const char *what){
        if(std::getenv("NM_SPX_TRACE_BATCH"))std::fprintf(stderr,"SPX PSO refusal: %s\n",what);
#if defined(__APPLE__) && defined(NM_SPX_GEN6)
        static std::atomic<unsigned> refused{0};
        if(refused.fetch_add(1,std::memory_order_relaxed)<24)
            os_log_error(OS_LOG_DEFAULT,"SPX Gen6 stage rejection: %{public}s mrt=%x fetch=%x flags=%x clip=%x attr=%u pf=%u",
                         what,b.fs_mrt_written_mask,b.fb_fetch_mask,b.flags,a.vs_clip_mask,a.attr_in,b.num_sampler_prefetch);
#endif
        return false;
    };
    // Accept by reflected capabilities, not shader names or digests.
    if(a.chip_id!=NM_AIR_CHIP_ADRENO_680_1 || b.chip_id!=a.chip_id ||
       a.stage!=NM_AIR_STAGE_VERTEX || b.stage!=NM_AIR_STAGE_FRAGMENT)return deny("stage");
    if(a.attr_in>16)return deny("attr");
    if(a.vs_clip_mask>0xffu)return deny("clip");
    if(b.fs_mrt_written_mask&~0xfu)return deny("mrt mask");
    if(b.fb_fetch_mask&~0xfu)return deny("fb fetch");
    if(b.num_sampler_prefetch>4)return deny("prefetch count");
    if(b.fs_fragcoord_compmask>15)return deny("fragcoord");
    if((b.flags&NM_AIR_REFL_DUAL_SRC_BLEND) &&
       ((b.fs_mrt_written_mask&~0x3u)!=0 || b.fs_mrt_regid[1]>=Invalid))return deny("dual src");
    if(b.flags&(NM_AIR_REFL_WRITES_SMASK|NM_AIR_REFL_SAMPLE_SHADING))return deny("fs output flags");
    if(b.num_sampler_prefetch){
        if(b.prefetch_bary_type>=7)return deny("prefetch bary");
        unsigned ij=b.fs_ij_regid[b.prefetch_bary_type];
        if(ij!=Invalid&&ij!=0)return deny("prefetch coordinates");
        for(unsigned i=0;i<b.num_sampler_prefetch;++i){
            const auto &c=b.sampler_prefetch[i];
            if(!valid_prefetch_cmd(c,c.tex_opc?c.tex_opc:1))return deny("prefetch command");
        }
    }
    for(const auto *sh:{v,f}){
        const auto &r=sh->reflection;
        if(!r.instrlen_blocks||r.instrlen_blocks>spx680::MaxBlocks||sh->ir3_byte_count<128ull*r.instrlen_blocks||
           r.pvtmem_size_bytes>spx680::MaxPerFiber||r.shared_size_bytes||r.constlen_vec4s>spx680::MaxConst||r.branchstack>63||
           r.full_reg_footprint>63||r.half_reg_footprint||!(r.flags&NM_AIR_REFL_MERGED_REGS)||
           (r.flags&NM_AIR_REFL_EARLY_PREAMBLE)||r.num_uavs||r.constant_data_size)return deny("register or program limit");
        if(r.binding_count && !r.bindings)return false;
        for(unsigned i=0;i<r.binding_count;i++){
            const auto &x=r.bindings[i];
            if(x.kind==NM_AIR_BIND_BUFFER_CONSTANT && x.desc_set==NM_AIR_DIRECT_UBO_DESC_SET &&
               x.desc_slot<16 && !(x.access&NM_AIR_ACCESS_WRITE))continue;
            if(x.access&NM_AIR_ACCESS_WRITE || x.desc_slot>=256 ||
               x.desc_set!=(sh==v?0u:1u))return deny("binding set/access");
            if(x.kind==NM_AIR_BIND_FRAMEBUFFER_FETCH && sh==f && x.metal_index<4 && (b.fb_fetch_mask&(1u<<x.metal_index)))continue;
            // The shared A6xx packer provides 1D, 2D/array, non-array 3D,
            // and Cube/CubeArray read-only descriptors in VS and FS.
            if(x.kind==NM_AIR_BIND_TEXTURE &&
               (x.tex_dim==1 || x.tex_dim==2 || (x.tex_dim==3 && !x.tex_array) || x.tex_dim==4))continue;
            if(x.kind==NM_AIR_BIND_SAMPLER||x.kind==NM_AIR_BIND_INLINE_SAMPLER)continue;
            if(x.kind!=NM_AIR_BIND_BUFFER_DEVICE && x.kind!=NM_AIR_BIND_BUFFER_CONSTANT)return deny("resource kind/dimension");
        }
    }
    const bool linked=nm_air_link_vs_fs(&a,&b,&p.link)==NM_AIR_OK && p.link.vs_out_count>0 &&
           p.link.vs_out_count<=32 && p.link.stride_in_vpc<=128 && p.link.pos_loc<128 &&
           p.link.clip_mask==a.vs_clip_mask;
    return linked||deny("linkage");
}

#include "pm4_a740/descriptors_a740.h"
#include "render_batch.inc"
#endif

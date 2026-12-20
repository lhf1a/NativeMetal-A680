// SPDX-License-Identifier: BSD-2-Clause-Patent
// Gen6-only NMCB path. Input bounds, checksum and generation were checked
// by nm_command_batch_validate_opts. Do not expose a partial IB on rejection.
namespace {
#include "pm4_a740/vertex_format.inc"
#include "pm4_a740/ubwc_a740.h"

// VFD fetch limits come from live registry leases, not the API object's
// reported length alone. Program every active binding again after restore.
template<typename Check>
const char *vertex_input(Stream &s,const NmVertexInputPayload &v,const Check &resource) {
    if(v.binding_count>16||v.attr_count>16)return "VFD count";
    for(unsigned i=0;i<v.binding_count;++i){
        auto &b=v.bindings[i];
        if(!b.size_bytes||b.size_bytes>UINT32_MAX||b.stride>65535||b.step_function>1||
           !resource(b.va,b.size_bytes,1))return "VFD buf";
    }
    struct ResolvedAttr { uint32_t buffer_index,offset,mask,reg; a6xx_format fmt; bool fp,instanced; a3xx_color_swap swap; };
    ResolvedAttr resolved[16]{};
    for(unsigned i=0;i<v.attr_count;++i){
        auto &a=v.attrs[i];
        if(a.buffer_index>=v.binding_count||a.offset>4095||(a.dst_regid&~0xfffu))return "VFD attr";
        auto &b=v.bindings[a.buffer_index];
        if(a.offset>=b.size_bytes)return "VFD attr";
        bool fp=true;uint32_t mask=0;
        a3xx_color_swap swap=WZYX;
        auto fmt=map_vertex_format(a.vertex_format,fp,mask,swap);
        if(fmt==FMT6_NONE)return "VFD fmt";
        unsigned reg=a.dst_regid&255u;
        if(reg>Invalid)return "VFD reg";
        if(a.dst_regid>>8)mask=a.dst_regid>>8;
        if(reg==Invalid)mask=0;
        resolved[i]={a.buffer_index,a.offset,mask,reg,fmt,fp,bool(b.step_function),swap};
    }
    s.reg(A6XX_VFD_CNTL_0(.fetch_cnt=v.attr_count,.decode_cnt=v.attr_count));
    for(unsigned i=0;i<v.binding_count;++i){
        auto &b=v.bindings[i];
        s.address(REG_A6XX_VFD_VERTEX_BUFFER_BASE(i),b.va);
        s.reg(A6XX_VFD_VERTEX_BUFFER_SIZE(i,.dword=uint32_t(b.size_bytes)));
        s.reg(A6XX_VFD_VERTEX_BUFFER_STRIDE(i,.dword=b.stride));
    }
    for(unsigned i=0;i<v.attr_count;++i){
        const auto &a=resolved[i];
        s.reg(A6XX_VFD_FETCH_INSTR_INSTR(i,.idx=a.buffer_index,.offset=a.offset,
              .instanced=a.instanced,.format=a.fmt,.swap=a.swap,.unk30=true,._float=a.fp));
        s.reg(A6XX_VFD_FETCH_INSTR_STEP_RATE(i,.dword=1));
        s.reg(A6XX_VFD_DEST_CNTL_INSTR(i,.writemask=a.mask,.regid=a.reg));
    }
    return nullptr;
}

// Passes and draws are records in the same bounded command table. A
// desktop transaction can exceed 32 passes and 256 draws without filling
// the IB. Keep the command/resource limits and check every emitted word.
constexpr uint32_t MaxCommands=16384;
constexpr uint32_t MaxIbWords=1000000u;
constexpr uint32_t MaxPixels=4096;
constexpr uint32_t copy_bytes_per_texel(uint32_t f){
    switch(f){
    case NM_FMT_A8_UNORM:
    case NM_FMT_R8_UNORM:case NM_FMT_R8_UNORM_SRGB:case NM_FMT_R8_SNORM:
    case NM_FMT_R8_UINT:case NM_FMT_R8_SINT:
        return 1;
    case NM_FMT_R16_UNORM:case NM_FMT_R16_SNORM:case NM_FMT_R16_UINT:
    case NM_FMT_R16_SINT:case NM_FMT_R16_FLOAT:
    case NM_FMT_RG8_UNORM:case NM_FMT_RG8_UNORM_SRGB:case NM_FMT_RG8_SNORM:
    case NM_FMT_RG8_UINT:case NM_FMT_RG8_SINT:
    case NM_FMT_B5G6R5_UNORM:case NM_FMT_A1BGR5_UNORM:case NM_FMT_ABGR4_UNORM:case NM_FMT_BGR5A1_UNORM:
        return 2;
    case NM_FMT_R32_UINT:case NM_FMT_R32_SINT:case NM_FMT_R32_FLOAT:
    case NM_FMT_RG16_UNORM:case NM_FMT_RG16_SNORM:case NM_FMT_RG16_UINT:
    case NM_FMT_RG16_SINT:case NM_FMT_RG16_FLOAT:
    case NM_FMT_RGBA8_UNORM:case NM_FMT_RGBA8_UNORM_SRGB:case NM_FMT_RGBA8_SNORM:
    case NM_FMT_RGBA8_UINT:case NM_FMT_RGBA8_SINT:
    case NM_FMT_BGRA8_UNORM:case NM_FMT_BGRA8_UNORM_SRGB:
    case NM_FMT_RGB10A2_UNORM:case NM_FMT_RGB10A2_UINT:
    case NM_FMT_RG11B10_FLOAT:case NM_FMT_RGB9E5_FLOAT:case NM_FMT_BGR10A2_UNORM:
        return 4;
    case NM_FMT_RG32_UINT:case NM_FMT_RG32_SINT:case NM_FMT_RG32_FLOAT:
    case NM_FMT_RGBA16_UNORM:case NM_FMT_RGBA16_SNORM:case NM_FMT_RGBA16_UINT:
    case NM_FMT_RGBA16_SINT:case NM_FMT_RGBA16_FLOAT:
        return 8;
    case NM_FMT_RGBA32_UINT:case NM_FMT_RGBA32_SINT:case NM_FMT_RGBA32_FLOAT:
        return 16;
    default:
        return 0;
    }
}
constexpr bool is_dual_blend_factor(uint32_t f){
    return f>=NM_BLEND_SRC1_COLOR && f<=NM_BLEND_ONE_MINUS_SRC1_ALPHA;
}
bool color_format(uint32_t fmt) {return render_format(fmt).bytes!=0;}
bool set_blend(Pipeline::Mrt &m,uint32_t fmt,bool allowDualSrc,uint32_t write_mask,uint32_t blend_enable,
               uint32_t src_rgb,uint32_t dst_rgb,uint32_t rgb_op,
               uint32_t src_a,uint32_t dst_a,uint32_t a_op) {
    if(write_mask>15 || blend_enable>1)return false;
    m.mask=write_mask;
    m.blend=blend_enable!=0;
    if(!m.blend)return true;
    if(render_format(fmt).integer)return false;
    constexpr adreno_rb_blend_factor factors[]={
        FACTOR_ZERO,FACTOR_ONE,FACTOR_SRC_COLOR,FACTOR_ONE_MINUS_SRC_COLOR,
        FACTOR_SRC_ALPHA,FACTOR_ONE_MINUS_SRC_ALPHA,FACTOR_DST_COLOR,FACTOR_ONE_MINUS_DST_COLOR,
        FACTOR_DST_ALPHA,FACTOR_ONE_MINUS_DST_ALPHA,FACTOR_SRC_ALPHA_SATURATE,
        FACTOR_CONSTANT_COLOR,FACTOR_ONE_MINUS_CONSTANT_COLOR,
        FACTOR_CONSTANT_ALPHA,FACTOR_ONE_MINUS_CONSTANT_ALPHA,
        FACTOR_SRC1_COLOR,FACTOR_ONE_MINUS_SRC1_COLOR,
        FACTOR_SRC1_ALPHA,FACTOR_ONE_MINUS_SRC1_ALPHA};
    constexpr a3xx_rb_blend_opcode ops[]={BLEND_DST_PLUS_SRC,BLEND_SRC_MINUS_DST,BLEND_DST_MINUS_SRC,
                                        BLEND_MIN_DST_SRC,BLEND_MAX_DST_SRC};
    if(std::max({src_rgb,dst_rgb,src_a,dst_a})>=std::size(factors)
       || std::max(rgb_op,a_op)>=std::size(ops))return false;
    if(!allowDualSrc && (is_dual_blend_factor(src_rgb)||is_dual_blend_factor(dst_rgb)||
                         is_dual_blend_factor(src_a)||is_dual_blend_factor(dst_a)))return false;
    m.src_rgb=factors[src_rgb];m.dst_rgb=factors[dst_rgb];
    m.src_a=factors[src_a];m.dst_a=factors[dst_a];
    m.rgb_op=ops[rgb_op];m.a_op=ops[a_op];
    return true;
}

bool set_pipeline(Pipeline &p,const NmRenderPipelinePayload &rp,
                  const NmRenderPipelineMrtExtPayload &mrtExt,
                  const NmRenderPipelineLinkageExtPayload &linkage,
                  const Frame &fb,bool hasDS) {
    if(rp.sample_count!=1||rp.fill_mode>1||rp.cull_mode>2||(rp.fs_flags&0xf001u)||(rp.vs_flags&1u)||
       !rp.vs_instrlen||!rp.fs_instrlen||rp.vs_instrlen>spx680::MaxBlocks||rp.fs_instrlen>spx680::MaxBlocks||
       rp.vs_full_regs>63||rp.fs_full_regs>63||rp.vs_half_regs||rp.fs_half_regs||
       rp.vs_branchstack>63||rp.fs_branchstack>63||!rp.vpc_stride||rp.vpc_stride>128||
       rp.pos_loc+uint64_t(4)>rp.vpc_stride||rp.num_nonpos_var>124||!rp.vs_out_count||
       rp.vs_out_count>32||rp.vfd_vertex_regid>Invalid||rp.vfd_instance_regid>Invalid||
       rp.ps_output_regid>Invalid||rp.vs_constlen_vec4s>spx680::MaxConst||rp.fs_constlen_vec4s>spx680::MaxConst||
       linkage.fs_fragcoord_compmask>15||linkage.fs_coord_xy_regid>Invalid||
       linkage.fs_coord_zw_regid>Invalid||(linkage.flags&NM_LINK_FLAG_SAMPLE_SHADING))return false;
    if((linkage.flags&NM_LINK_FLAG_FRAG_FACE) && linkage.fs_face_regid>=Invalid)return false;
    if(rp.psize_loc!=255u&&(rp.psize_loc>=rp.vpc_stride ||
       (rp.psize_loc>=rp.pos_loc&&rp.psize_loc<rp.pos_loc+4u)))return false;
    const bool fsDual=(linkage.flags&NM_LINK_FLAG_DUAL_SRC_BLEND)!=0;
    p.fs_dual_src=false;p.blend_dual_src=false;p.src1_regid=Invalid;p.src1_half=false;
    p.depth_regid=Invalid;p.cull_mode=rp.cull_mode;p.wireframe=(rp.fill_mode==1u);
    if(mrtExt.mrt_count==0){
        if(fsDual)return false;
        if(fb.color_count==0 || rp.mrt0_format==NM_FMT_NONE){
            if(!hasDS)return false;
            p.mrt_count=0;
            for(unsigned i=0;i<4;++i){
                p.mrts[i]={};p.mrts[i].regid=Invalid;p.mrts[i].mask=0;p.mrts[i].blend=false;
            }
        }else{
            if(fb.color_count!=1||!fb.colors[0].va||rp.mrt0_format!=fb.colors[0].format)return false;
            p.mrt_count=1;
            p.mrts[0]={};
            if(!set_blend(p.mrts[0],fb.colors[0].format,false,rp.color_write_mask,rp.blend_enable,
                          rp.src_rgb_factor,rp.dst_rgb_factor,rp.rgb_blend_op,
                          rp.src_alpha_factor,rp.dst_alpha_factor,rp.alpha_blend_op))return false;
            p.mrts[0].regid=rp.ps_output_regid;
            p.mrts[0].half=(rp.fs_flags&4)!=0;
        }
    }else{
        if(mrtExt.mrt_count>4||mrtExt.fs_depth_regid>Invalid||mrtExt.fs_smask_regid!=Invalid||mrtExt.flags)
            return false;
        if(fsDual){
            if(mrtExt.mrt_count!=1||fb.color_count<1||!fb.colors[0].va||
               mrtExt.mrts[1].ps_output_regid>=Invalid||mrtExt.mrts[1].ps_output_half>1)
                return false;
            p.fs_dual_src=true;
            p.src1_regid=mrtExt.mrts[1].ps_output_regid;
            p.src1_half=mrtExt.mrts[1].ps_output_half!=0;
        }
        p.depth_regid=mrtExt.fs_depth_regid;
        p.mrt_count=fb.color_count;
        for(unsigned i=0;i<4;++i){
            const bool activeColor=i<fb.color_count && fb.colors[i].va!=0;
            if(activeColor){
                if(i>=mrtExt.mrt_count)return false;
                const auto &ms=mrtExt.mrts[i];
                if(ms.pixel_format!=fb.colors[i].format||ms.ps_output_regid>Invalid||ms.ps_output_half>1)
                    return false;
                p.mrts[i]={};
                const bool allowDual=(fsDual && i==0 && mrtExt.mrt_count==1);
                if(!set_blend(p.mrts[i],ms.pixel_format,allowDual,ms.color_write_mask,ms.blend_enable,
                              ms.src_rgb_factor,ms.dst_rgb_factor,ms.rgb_blend_op,
                              ms.src_alpha_factor,ms.dst_alpha_factor,ms.alpha_blend_op))return false;
                if(allowDual && ms.blend_enable &&
                   (is_dual_blend_factor(ms.src_rgb_factor)||is_dual_blend_factor(ms.dst_rgb_factor)||
                    is_dual_blend_factor(ms.src_alpha_factor)||is_dual_blend_factor(ms.dst_alpha_factor)))
                    p.blend_dual_src=true;
                p.mrts[i].regid=ms.ps_output_regid;
                p.mrts[i].half=ms.ps_output_half!=0;
            }else{
                if(i<mrtExt.mrt_count && mrtExt.mrts[i].pixel_format!=NM_FMT_NONE)return false;
                p.mrts[i]={};p.mrts[i].regid=Invalid;p.mrts[i].mask=0;p.mrts[i].blend=false;
            }
        }
    }
    p.fetch_mask=uint8_t((rp.fs_flags>>8u)&0xffu);
    if(p.fetch_mask&~0xfu)return false;
    for(unsigned i=0;i<4;++i){
        if((p.fetch_mask&(1u<<i)) && (i>=fb.color_count || !fb.colors[i].va))return false;
    }
    p.vs_blocks=rp.vs_instrlen;p.ps_blocks=rp.fs_instrlen;
    p.vs_full=rp.vs_full_regs;p.ps_full=rp.fs_full_regs;
    p.ps_branch=rp.fs_branchstack;p.vs_branch=rp.vs_branchstack;
    p.vs_const=(rp.vs_constlen_vec4s+3u)&~3u;p.ps_const=(rp.fs_constlen_vec4s+3u)&~3u;
    if(p.vs_const+p.ps_const>spx680::MaxConst)return false;
    p.lateZ=(linkage.flags&(NM_LINK_FLAG_FS_HAS_KILL|NM_LINK_FLAG_FORCE_LATE_Z))!=0 || (p.depth_regid!=Invalid);
    p.eoq=linkage.flags&NM_LINK_FLAG_PREFETCH_END_OF_QUAD;
    p.vertex_id=rp.vfd_vertex_regid;p.instance_id=rp.vfd_instance_regid;
    p.wide=(rp.fs_flags&2)!=0;
    p.face_regid=(linkage.flags&NM_LINK_FLAG_FRAG_FACE)?linkage.fs_face_regid:Invalid;
    p.pixlod=(linkage.flags&NM_LINK_FLAG_NEED_PIXLOD)!=0;
    p.quad=(linkage.flags&NM_LINK_FLAG_NEED_FULL_QUAD)!=0;
    p.coord_mask=linkage.fs_fragcoord_compmask;
    p.xy=p.coord_mask?linkage.fs_coord_xy_regid:Invalid;
    p.zw=p.coord_mask?linkage.fs_coord_zw_regid:Invalid;
    for(unsigned i=0;i<7;i++){
        if(linkage.fs_ij_regid[i]>Invalid)return false;
        p.ij[i]=linkage.fs_ij_regid[i];
    }
    auto &l=p.link;
    l.vs_out_count=rp.vs_out_count;l.stride_in_vpc=rp.vpc_stride;
    l.pos_loc=rp.pos_loc;l.psize_loc=rp.psize_loc;l.num_nonpos_var=rp.num_nonpos_var;
    l.primid_loc=255;l.viewid_loc=255;
    for(unsigned i=0;i<16;i++)l.vs_out_reg[i]=i<4?rp.vs_out_reg[i]:linkage.vs_out_reg[i];
    for(unsigned i=0;i<8;i++){
        l.vs_vpc_dst[i]=i<4?rp.vs_vpc_dst[i]:linkage.vs_vpc_dst[i];
        l.vpc_interp_mode[i]=linkage.vpc_interp_mode[i];
        l.vpc_ps_repl_mode[i]=linkage.vpc_ps_repl_mode[i];
    }
    std::copy_n(linkage.varmask,4,l.varmask);
    return true;
}

void flush_color(Stream &s,uint64_t done){
    s.cmd(CP_WAIT_FOR_IDLE,{});
    s.cmd(CP_EVENT_WRITE,{0x1d,lo(done),hi(done),0x6805d001});
    s.cmd(CP_WAIT_FOR_IDLE,{});s.cmd(CP_WAIT_MEM_WRITES,{});s.cmd(CP_WAIT_FOR_ME,{});
}
void invalidate(Stream &s){
    s.cmd(CP_EVENT_WRITE,{0x19});s.cmd(CP_EVENT_WRITE,{0x31});s.cmd(CP_WAIT_FOR_IDLE,{});
}
bool clear_color(Stream &s,const Frame &fb,uint64_t va,uint64_t done,const uint32_t *bits) {
    const bool d32=(fb.format==NM_FMT_DEPTH32_FLOAT||fb.format==NM_FMT_DEPTH32_FLOAT_STENCIL8);
    const bool d16=(fb.format==NM_FMT_DEPTH16_UNORM);
    const bool depth=d32||d16;
    const auto color=render_format(fb.format);
    if(!depth&&!color.bytes)return false;
    uint32_t col[4]{};
    a6xx_format fmt=color.hw;
    a6xx_2d_ifmt ifmt=color.ifmt;
    a6xx_sp_a2d_output_ifmt_type outType=OUTPUT_IFMT_2D_FLOAT;
    bool half=false;
    unsigned channels=color.channels;
    a3xx_color_swap swap=color.swap;
    if(depth){
        const float z=std::bit_cast<float>(bits[0]);
        if(!std::isfinite(z)||z<0||z>1)return false;
        if(d16){
            fmt=FMT6_16_UNORM;ifmt=R2D_FLOAT32;
            const float q=std::clamp(z,0.f,1.f);
            const float u16=float(std::lround(q*65535.f))/65535.f;
            col[0]=std::bit_cast<uint32_t>(u16);
        }else{
            fmt=FMT6_32_FLOAT;ifmt=R2D_FLOAT32;
            col[0]=bits[0];
        }
        channels=1;swap=WZYX;
    }else if(color.integer){
        outType=color.is_signed?OUTPUT_IFMT_2D_SINT:OUTPUT_IFMT_2D_UINT;
        for(int i=0;i<4;i++)col[i]=bits[i];
    }else{
        const bool isA8=(fb.format==NM_FMT_A8_UNORM);
        const bool isSnorm8=(fb.format==NM_FMT_R8_SNORM||fb.format==NM_FMT_RG8_SNORM||fb.format==NM_FMT_RGBA8_SNORM);
        const bool isUnorm16=(fb.format==NM_FMT_R16_UNORM||fb.format==NM_FMT_RG16_UNORM||fb.format==NM_FMT_RGBA16_UNORM);
        const bool isSnorm16=(fb.format==NM_FMT_R16_SNORM||fb.format==NM_FMT_RG16_SNORM||fb.format==NM_FMT_RGBA16_SNORM);
        half=(ifmt==R2D_FLOAT16);
        const bool ten=(fmt==FMT6_10_10_10_2_UNORM_DEST);
        for(int i=0;i<4;i++){
            auto f=std::bit_cast<float>(bits[i]);
            if(!std::isfinite(f))return false;
            if(isA8){
                col[i]=(i==3)?uint32_t(std::lround(std::clamp(f,0.f,1.f)*255.f)):0u;
            }else if(isSnorm8){
                const int32_t v=int32_t(std::lround(std::clamp(f,-1.f,1.f)*127.f));
                col[i]=uint32_t(uint8_t(int8_t(v)));
            }else if(isUnorm16){
                const float u16=float(std::lround(std::clamp(f,0.f,1.f)*65535.f))/65535.f;
                col[i]=std::bit_cast<uint32_t>(u16);
            }else if(isSnorm16){
                const float s16=float(std::lround(std::clamp(f,-1.f,1.f)*32767.f))/32767.f;
                col[i]=std::bit_cast<uint32_t>(s16);
            }else if(half){
                // RB_A2D accepts half lanes for FP16, RG11B10F and normalized 10:10:10:2.
                const float val=ten?std::clamp(f,0.f,1.f):f;
                col[i]=std::bit_cast<uint16_t>(static_cast<_Float16>(val));
            }else if(ifmt==R2D_FLOAT32){
                col[i]=bits[i];
            }else{
                f=std::clamp(f,0.f,1.f);
                if(color.srgb&&i<3)
                    f=f<=0.0031308f?12.92f*f:1.055f*std::pow(f,1.f/2.4f)-0.055f;
                col[i]=uint32_t(std::lround(f*255.f));
            }
        }
        if(swap==WXYZ)std::swap(col[0],col[2]);
    }
    const auto spFmt=(fmt==FMT6_10_10_10_2_UNORM_DEST)?FMT6_16_16_16_16_FLOAT:fmt;
    s.cmd(CP_WAIT_FOR_IDLE,{});s.cmd(CP_SET_MARKER,{12});
    s.reg(RB_CCU_CNTL(A6XX,.color_offset=4*65536));
    s.reg(A6XX_RB_A2D_PIXEL_CNTL());
    s.reg(A6XX_RB_A2D_BLT_CNTL(.solid_color=true,.color_format=fmt,.mask=channels,.ifmt=ifmt));
    s.reg(GRAS_A2D_BLT_CNTL(A6XX,.solid_color=true,.color_format=fmt,.mask=channels,.ifmt=ifmt));
    s.reg(SP_A2D_OUTPUT_INFO(A6XX,.half_precision=half,.ifmt_type=outType,.color_format=spFmt,.mask=channels));
    s.reg(A6XX_RB_A2D_DEST_BUFFER_INFO(.color_format=fmt,.tile_mode=depth?TILE6_3:TILE6_LINEAR));
    s.address(REG_A6XX_RB_A2D_DEST_BUFFER_BASE,va);
    s.reg(A6XX_RB_A2D_DEST_BUFFER_PITCH(fb.pitch));
    s.reg(GRAS_A2D_DEST_TL(A6XX,.x=0,.y=0));
    s.reg(GRAS_A2D_DEST_BR(A6XX,.x=fb.width-1,.y=fb.height-1));
    s.word(pm4_pkt4_hdr(REG_A6XX_RB_A2D_CLEAR_COLOR_DW0,4));
    for(auto x:col)s.word(x);
    s.cmd(CP_WAIT_FOR_IDLE,{});s.cmd(CP_BLIT,{3});
    flush_color(s,done);invalidate(s);
    if(depth){s.cmd(CP_EVENT_WRITE,{0x18});s.cmd(CP_WAIT_FOR_IDLE,{});}
    return s.good;
}

// Standalone Metal Stencil8. On Gen6 an S8-only attachment has D32
// format metadata but its only storage is the tiled one-byte S8 plane.
// Depth testing, depth reads and depth writes MUST all stay disabled.
bool clear_s8(Stream &s,const Frame &fb,uint64_t va,uint32_t pitch,uint64_t done,uint32_t value){
    // Integer, not normalized: clearing to 0x37 must not produce 0xff.
    s.cmd(CP_WAIT_FOR_IDLE,{});s.cmd(CP_SET_MARKER,{12});
    s.reg(RB_CCU_CNTL(A6XX,.color_offset=4*65536));
    s.reg(A6XX_RB_A2D_PIXEL_CNTL());
    s.reg(A6XX_RB_A2D_BLT_CNTL(.solid_color=true,.color_format=FMT6_8_UINT,.mask=15,.ifmt=R2D_INT8));
    s.reg(GRAS_A2D_BLT_CNTL(A6XX,.solid_color=true,.color_format=FMT6_8_UINT,.mask=15,.ifmt=R2D_INT8));
    s.reg(SP_A2D_OUTPUT_INFO(A6XX,.ifmt_type=OUTPUT_IFMT_2D_UINT,.color_format=FMT6_8_UINT,.mask=15));
    s.reg(A6XX_RB_A2D_DEST_BUFFER_INFO(.color_format=FMT6_8_UINT,.tile_mode=TILE6_3));
    s.address(REG_A6XX_RB_A2D_DEST_BUFFER_BASE,va);
    s.reg(A6XX_RB_A2D_DEST_BUFFER_PITCH(pitch));
    s.reg(GRAS_A2D_DEST_TL(A6XX,.x=0,.y=0));
    s.reg(GRAS_A2D_DEST_BR(A6XX,.x=fb.width-1,.y=fb.height-1));
    s.word(pm4_pkt4_hdr(REG_A6XX_RB_A2D_CLEAR_COLOR_DW0,4));
    s.word(value&255u);s.word(0);s.word(0);s.word(0);
    s.cmd(CP_WAIT_FOR_IDLE,{});s.cmd(CP_BLIT,{3});
    flush_color(s,done);invalidate(s);
    s.cmd(CP_EVENT_WRITE,{0x18});s.cmd(CP_WAIT_FOR_IDLE,{});
    return s.good;
}

struct S8Face {
    adreno_compare_func compare;
    adreno_stencil_op fail,pass,zfail;
    unsigned write;
};

S8Face s8_face(uint32_t bits,uint32_t write){
    // A missing face uses independent ALWAYS/KEEP and never writes. Do
    // not mirror the other face's replace operation into the nil face.
    if(!bits)return {FUNC_ALWAYS,STENCIL_KEEP,STENCIL_KEEP,STENCIL_KEEP,0};
    constexpr adreno_compare_func cmp[]={FUNC_NEVER,FUNC_LESS,FUNC_EQUAL,FUNC_LEQUAL,
                                         FUNC_GREATER,FUNC_NOTEQUAL,FUNC_GEQUAL,FUNC_ALWAYS};
    constexpr adreno_stencil_op ops[]={STENCIL_KEEP,STENCIL_ZERO,STENCIL_REPLACE,STENCIL_INCR_CLAMP,
                                       STENCIL_DECR_CLAMP,STENCIL_INVERT,STENCIL_INCR_WRAP,STENCIL_DECR_WRAP};
    return {cmp[bits&7],ops[(bits>>4)&7],ops[(bits>>8)&7],ops[(bits>>12)&7],write&255};
}

bool valid_s8_state(const NmDepthStencilPayload &ds) {
    auto valid_face=[](uint32_t bits){
        return !bits || ((bits&0x10000u) && !(bits&~0x17777u));
    };
    return ds.stencil_enable<=1 && !(ds.stencil_ref>>16) &&
           valid_face(ds.stencil_front_word) && valid_face(ds.stencil_back_word);
}

void bind_stencil_state(Stream &s,const NmDepthStencilPayload &ds,uint64_t sva,
                        uint32_t spitch,uint32_t slayer){
    const bool en=ds.stencil_enable!=0;
    const auto mask=ds.stencil_read_write_mask;
    const auto f=s8_face(ds.stencil_front_word,mask>>16);
    const auto b=s8_face(ds.stencil_back_word,mask>>24);
    s.reg(RB_STENCIL_BUFFER_INFO(A6XX,.separate_stencil=true));
    s.reg(A6XX_RB_STENCIL_BUFFER_PITCH(.rb_stencil_buffer_pitch=spitch));
    s.reg(A6XX_RB_STENCIL_BUFFER_ARRAY_PITCH(.rb_stencil_buffer_array_pitch=slayer));
    s.address(REG_A6XX_RB_STENCIL_BUFFER_BASE,sva);
    s.reg(A6XX_RB_STENCIL_GMEM_BASE(0));
    s.reg(A6XX_RB_STENCIL_CNTL(.stencil_enable=en,.stencil_enable_bf=en,.stencil_read=en,
        .func=f.compare,.fail=f.fail,.zpass=f.pass,.zfail=f.zfail,
        .func_bf=b.compare,.fail_bf=b.fail,.zpass_bf=b.pass,.zfail_bf=b.zfail));
    s.reg(GRAS_SU_STENCIL_CNTL(A6XX,.stencil_enable=en));
    s.reg(A6XX_RB_STENCIL_REF_CNTL(.ref=ds.stencil_ref&255u,.bfref=(ds.stencil_ref>>8)&255u));
    s.reg(A6XX_RB_STENCIL_MASK(.mask=mask&255u,.bfmask=(mask>>8)&255u));
    s.reg(A6XX_RB_STENCIL_WRITE_MASK(.wrmask=f.write,.bfwrmask=b.write));
}

void bind_s8(Stream &s,const NmDepthStencilPayload &ds,uint64_t va,
             uint32_t pitch,uint32_t layer){
    // Gen6 has no stencil tilemode field. TILE6_3 is implicit with the
    // separate stencil flag. No GMEM, UBWC, depth plane or LRZ access.
    s.reg(A6XX_RB_DEPTH_CNTL());
    s.reg(GRAS_SU_DEPTH_CNTL(A6XX));
    s.reg(RB_DEPTH_BUFFER_INFO(A6XX,.depth_format=DEPTH6_32,.tilemode=TILE6_3));
    s.reg(GRAS_SU_DEPTH_BUFFER_INFO(A6XX,.depth_format=DEPTH6_32));
    s.reg(A6XX_RB_DEPTH_BUFFER_PITCH(.rb_depth_buffer_pitch=pitch));
    s.reg(A6XX_RB_DEPTH_BUFFER_ARRAY_PITCH(.rb_depth_buffer_array_pitch=layer));
    s.address(REG_A6XX_RB_DEPTH_BUFFER_BASE,va);
    s.reg(A6XX_RB_DEPTH_GMEM_BASE(0));
    s.address(REG_A6XX_RB_DEPTH_FLAG_BUFFER_BASE,0);
    s.reg(A6XX_RB_DEPTH_FLAG_BUFFER_PITCH());
    s.reg(A6XX_RB_DEPTH_PLANE_CNTL(.z_mode=A6XX_LATE_Z));
    s.reg(GRAS_SU_DEPTH_PLANE_CNTL(A6XX,.z_mode=A6XX_LATE_Z));
    bind_stencil_state(s,ds,va,pitch,layer);
}

void unbind_s8(Stream &s){
    // Follow the final depth flush even if the pass ended in a barrier.
    s.reg(A6XX_RB_STENCIL_CNTL());
    s.reg(GRAS_SU_STENCIL_CNTL(A6XX));
    s.reg(RB_STENCIL_BUFFER_INFO(A6XX));
    s.address(REG_A6XX_RB_STENCIL_BUFFER_BASE,0);
    s.reg(RB_DEPTH_BUFFER_INFO(A6XX,.depth_format=DEPTH6_NONE));
    s.reg(GRAS_SU_DEPTH_BUFFER_INFO(A6XX,.depth_format=DEPTH6_NONE));
    s.address(REG_A6XX_RB_DEPTH_BUFFER_BASE,0);
}

// D32F/D16/D32F_S8/S8, non-compressed Gen6 TILE6_3 only. Never
// reinterpret a linear IOSurface or UBWC4 attachment as depth.
struct Depth {
    uint64_t va=0,stencilVa=0;
    uint32_t pitch=0,layer=0,stencilPitch=0,stencilLayer=0;
    a6xx_depth_format depthFmt=DEPTH6_NONE;
    NmDepthStencilPayload state{};
    bool hasDepth=false,hasStencil=false,frontCW=true;
    bool active() const {return hasDepth||hasStencil;}
    void bind(Stream &s) const {
        if(!active())return;
        if(hasStencil && !hasDepth){bind_s8(s,state,stencilVa,stencilPitch,stencilLayer);return;}
        constexpr adreno_compare_func compare[]={FUNC_NEVER,FUNC_LESS,FUNC_EQUAL,FUNC_LEQUAL,
                                                FUNC_GREATER,FUNC_NOTEQUAL,FUNC_GEQUAL,FUNC_ALWAYS};
        s.reg(RB_DEPTH_BUFFER_INFO(A6XX,.depth_format=depthFmt,.tilemode=TILE6_3));
        s.reg(A6XX_RB_DEPTH_BUFFER_PITCH(.rb_depth_buffer_pitch=pitch));
        s.reg(A6XX_RB_DEPTH_BUFFER_ARRAY_PITCH(.rb_depth_buffer_array_pitch=layer));
        s.address(REG_A6XX_RB_DEPTH_BUFFER_BASE,va);
        s.reg(A6XX_RB_DEPTH_GMEM_BASE(0));
        s.address(REG_A6XX_RB_DEPTH_FLAG_BUFFER_BASE,0);
        s.reg(A6XX_RB_DEPTH_FLAG_BUFFER_PITCH());
        s.reg(GRAS_SU_DEPTH_BUFFER_INFO(A6XX,.depth_format=depthFmt));
        s.reg(A6XX_RB_DEPTH_CNTL(.z_test_enable=bool(state.depth_test_enable),
              .z_write_enable=bool(state.depth_write_enable),.zfunc=compare[state.depth_compare_func],
              .z_clamp_enable=true,.z_read_enable=bool(state.depth_test_enable)));
        s.reg(GRAS_SU_DEPTH_CNTL(A6XX,.z_test_enable=bool(state.depth_test_enable)));
        if(hasStencil)bind_stencil_state(s,state,stencilVa,stencilPitch,stencilLayer);
    }
    void flush(Stream &s,uint64_t done) const {
        if(!active())return;
        s.cmd(CP_WAIT_FOR_IDLE,{});
        s.cmd(CP_EVENT_WRITE,{0x1c,lo(done),hi(done),0x6805d002});
        s.cmd(CP_WAIT_FOR_IDLE,{});s.cmd(CP_WAIT_MEM_WRITES,{});s.cmd(CP_WAIT_FOR_ME,{});
        s.cmd(CP_EVENT_WRITE,{0x18});s.cmd(CP_WAIT_FOR_IDLE,{});
    }
};

bool feedback(Stream &s,const Frame &fb,uint8_t fetch_mask,uint64_t scratch){
    // Native linear MRT0..3 as non-bindless textures. The queue owns one
    // page; [0,4) holds the CCU event and [64,320) up to 4 descriptors.
    uint32_t num_tex=0;
    for(unsigned i=0;i<4;++i)if(fetch_mask&(1u<<i))num_tex=i+1u;
    if(!num_tex)return false;
    uint32_t words[4*16]{};
    for(unsigned i=0;i<num_tex;++i){
        if(!(fetch_mask&(1u<<i)))continue;
        if(i>=fb.color_count||!fb.colors[i].va)return false;
        const auto &ct=fb.colors[i];
        NmA740TextureDescParams desc{};
        desc.gpu_va=ct.va; desc.width=fb.width;desc.height=fb.height;
        desc.depth_or_layers=1;desc.stride_bytes=ct.pitch;desc.mip_levels=1;desc.sample_count=1;
        desc.layout=NM_LAYOUT_LINEAR;desc.pixel_format=ct.format;desc.tex_type=NM_A740_TEX_2D;
        if(nm_a740_pack_texture_descriptor(&desc,words+i*16)!=NM_EMIT_OK)return false;
    }
    const auto va=scratch+64;
    const uint32_t count=num_tex*16u;
    s.cmd(CP_WAIT_FOR_IDLE,{});
    s.word(pm4_pkt7_hdr(CP_MEM_WRITE,2+count));s.word(lo(va));s.word(hi(va));
    for(uint32_t k=0;k<count;++k)s.word(words[k]);
    s.cmd(CP_WAIT_MEM_WRITES,{});s.cmd(CP_WAIT_FOR_ME,{});
    const auto load=CP_LOAD_STATE6_0(.state_type=ST6_CONSTANTS,.state_src=SS6_INDIRECT,
        .state_block=SB6_FS_TEX,.num_unit=num_tex);
    s.cmd(CP_LOAD_STATE6_FRAG,{lo(load.value),lo(va),hi(va)});
    s.address(REG_A6XX_SP_PS_TEXMEMOBJ_BASE,va);
    s.reg(A6XX_SP_PS_TSIZE(.sp_ps_tsize=num_tex));
    return s.good;
}

bool viewport(Stream &s,Frame fb,const NmViewportScissorPayload &v){
    if(!std::isfinite(v.origin_x)||!std::isfinite(v.origin_y)||!std::isfinite(v.width)||!std::isfinite(v.height)||
       std::abs(v.origin_x)>32768||std::abs(v.origin_y)>32768||
       v.width<=0||v.height<=0||v.width>32768||v.height>32768||
       v.znear!=0||v.zfar!=1||v.viewport_index||v.viewport_count!=1||v.flags)return false;
    // Preserve the original transform. Intersection affects the raster
    // bounds only. QuartzCore can issue an entirely clipped draw.
    auto edge=[](double x,unsigned limit){
        return unsigned(std::clamp(std::ceil(x-.5),0.,double(limit)));
    };
    const unsigned x0=edge(v.origin_x,fb.width),y0=edge(v.origin_y,fb.height);
    const unsigned x1=edge(double(v.origin_x)+v.width,fb.width);
    const unsigned y1=edge(double(v.origin_y)+v.height,fb.height);
    const bool off=x1<=x0||y1<=y0;
    s.reg(GRAS_SC_VIEWPORT_SCISSOR_TL(A6XX,0,.x=off?1u:x0,.y=off?1u:y0));
    s.reg(GRAS_SC_VIEWPORT_SCISSOR_BR(A6XX,0,.x=off?0u:x1-1,.y=off?0u:y1-1));
    s.reg(GRAS_CL_VIEWPORT_XOFFSET(A6XX,0,.gras_cl_viewport_xoffset=v.origin_x+v.width*.5f));
    s.reg(GRAS_CL_VIEWPORT_XSCALE(A6XX,0,.gras_cl_viewport_xscale=v.width*.5f));
    s.reg(GRAS_CL_VIEWPORT_YOFFSET(A6XX,0,.gras_cl_viewport_yoffset=v.origin_y+v.height*.5f));
    s.reg(GRAS_CL_VIEWPORT_YSCALE(A6XX,0,.gras_cl_viewport_yscale=-v.height*.5f));
    const bool empty=off||!v.scissor_w||!v.scissor_h||v.scissor_x>=fb.width||v.scissor_y>=fb.height;
    const unsigned sx=unsigned(std::min<uint64_t>(fb.width,uint64_t(v.scissor_x)+v.scissor_w));
    const unsigned sy=unsigned(std::min<uint64_t>(fb.height,uint64_t(v.scissor_y)+v.scissor_h));
    s.reg(GRAS_SC_SCREEN_SCISSOR_TL(A6XX,0,.x=empty?1u:v.scissor_x,.y=empty?1u:v.scissor_y));
    s.reg(GRAS_SC_SCREEN_SCISSOR_BR(A6XX,0,.x=empty?0u:sx-1,.y=empty?0u:sy-1));
    return s.good;
}

// SPDX-License-Identifier: BSD-2-Clause-Patent
// A680.1 direct compute. The input is a validated command batch, not PM4.
// Keep all state batch-local and publish nothing on a late failure. See
// spx_scale.rs for the single-dispatch packet/control-word reference.
struct Gen6Compute {
    using Reflection = nm::pm4::NmComputePipelineReflection;
    Reflection r{};
    uint64_t code=0, tables[4]{};
    uint32_t count=0,full=0,half=0,branch=0,dispatches=0;
    struct Ubo { uint64_t va; uint32_t units; bool set; };
    Ubo ubos[16]{};
    // Never reuse shader constants from a different pipeline. Stage-5
    // immediates and driver params can be updated independently in one CB.
    std::vector<uint32_t> constants;
    static bool handles(const NmCommandRecord &cmd) {
        return cmd.opcode==NM_CMD_BIND_COMPUTE_PIPELINE ||
               cmd.opcode==NM_CMD_SET_COMPUTE_BINDLESS ||
               cmd.opcode==NM_CMD_DISPATCH_COMPUTE ||
               ((cmd.opcode==NM_CMD_SET_GRAPHICS_CONSTANTS ||
                 cmd.opcode==NM_CMD_SET_SHADER_UBO) && cmd.inline_args[0]==5);
    }

    template<class Check>
    const char *encode(Stream &s,const NmCommandRecord &cmd,const uint8_t *payload,
                       const uint8_t *bytes,const NmCommandBatchHeader &h,
                       const Check &resource,uint64_t done) {
        using namespace nm::pm4;
        const auto *a=cmd.inline_args;
        // The VA must fit the resource named by this record, even if a
        // different descriptor in the same slab would cover the request.
        auto leased=[&](uint64_t va,uint64_t size,unsigned alignment){
            if(cmd.resource_count!=1||cmd.resource_start>=h.resource_count||
               !resource(va,size,alignment))return false;
            NmResourceDescriptor d{};
            std::memcpy(&d,bytes+h.resources_offset+size_t(cmd.resource_start)*sizeof(d),sizeof(d));
            return d.layout==NM_LAYOUT_LINEAR && (d.visibility.gpu_access_mask&1u) &&
                   va>=d.gpu_addr.va && size<=d.gpu_addr.size_bytes &&
                   va-d.gpu_addr.va<=d.gpu_addr.size_bytes-size;
        };
        if(cmd.opcode==NM_CMD_BIND_COMPUTE_PIPELINE){
            if(cmd.payload_bytes!=sizeof(r)||a[1]>spx680::MaxConst||
               a[2]>63||a[3]>63||a[4]>63||!(a[2]||a[3]))return "CS bind";
            std::memcpy(&r,payload,sizeof(r));
            // Z-first and tiled order are scheduling preferences on newer
            // chips. No WGE tile fields, LPAC, or early preamble on SQ2.
            if(!r.instrlen || r.instrlen>spx680::MaxBlocks ||
               !leased(a[0],128ull*r.instrlen,128))return "CS code range";
            if(r.shared_size_bytes>32768||r.threadsize_mode>1||r.ntex_nsamp_nuav||
               (r.flags&~0x3feu)||r.linear_local_id_regid!=Invalid||
               (r.wgid_constid!=Invalid && (r.wgid_constid<0xc0u || r.wgid_constid>=0xe0u))||r.local_id_regid>Invalid||
               r.wgsize_constid!=Invalid||r.wgoffset_constid!=Invalid)
                return "CS reflection";
            const spx680::Scratch scratch{r.pvtmem_va,r.pvtmem_size_per_item,
                r.pvtmem_total_size,bool(r.pvtmem_size_per_item && (r.flags&NM_CS_REFLECT_PVT_PER_WAVE))};
            if(r.pvtmem_hw_stack_size||r.pvtmem_stack_offset!=scratch.perSP||
               !scratch.check(resource))return "CS private allocation";
            if(scratch.va && scratch.va<a[0]+128ull*r.instrlen &&
               a[0]<scratch.va+uint64_t(scratch.perSP)*spx680::SPs)
                return "CS code scratch alias";
            code=a[0];count=lo(a[1]);full=lo(a[2]);half=lo(a[3]);branch=lo(a[4]);
            constants.clear();
            std::memset(ubos,0,sizeof(ubos));
            // Bindless pool slots persist across compatible pipeline binds,
            // as permitted by the frontend's descriptor caching contract.
            return nullptr;
        }
        if(cmd.opcode==NM_CMD_SET_COMPUTE_BINDLESS){
            if(cmd.payload_bytes||a[0]>=std::size(tables)||a[3]||a[4]||
               !a[2]||(a[2]&63)||!leased(a[1],a[2],64))return "CS descriptor lease";
            tables[a[0]]=a[1];
            return nullptr;
        }
        if(!code)return "CS missing pipeline";
        if(cmd.opcode==NM_CMD_SET_SHADER_UBO){
            if(cmd.payload_bytes||a[1]>=std::size(ubos)||a[4]||bool(a[2])!=bool(a[3])||
               a[3]>32767u*16u)return "CS UBO";
            const uint32_t units=lo(a[3]+15)/16;
            if(units?!leased(a[2],uint64_t(units)*16,16):cmd.resource_count!=0)
                return "CS UBO lease";
            ubos[a[1]]={a[2],units,true};
            return nullptr;
        }
        auto upload=[&](uint64_t off){
            if(!cmd.payload_bytes||off>=count||cmd.payload_bytes>(count-off)*16u)return false;
            const size_t n=(cmd.payload_bytes+15u)/16u;
            if(constants.size()<(off+n)*4u)constants.resize((off+n)*4u);
            auto *dst=constants.data()+off*4u;
            std::memset(dst,0,n*16u);
            std::memcpy(dst,payload,cmd.payload_bytes);
            return true;
        };
        if(cmd.opcode==NM_CMD_SET_GRAPHICS_CONSTANTS){
            if(cmd.resource_count||a[2]||a[3]||a[4]||!upload(a[1]))return "CS direct constants";
            return nullptr;
        }
        if(cmd.opcode!=NM_CMD_DISPATCH_COMPUTE)return "CS opcode";
        // DispatchCompute normally refers to the previously bound slice.
        // Legacy pool-only dispatch records do not carry a subrange size.
        if(cmd.resource_count||a[4]||((r.flags&0x1eu)&&!tables[0]))return "CS primary table";
        const uint32_t groups[]={lo(a[0]),hi(a[0]),lo(a[1])};
        const uint32_t local[]={lo(a[2]),hi(a[2]),lo(a[3])};
        const uint32_t last[]={hi(a[1])&65535u,hi(a[1])>>16,hi(a[3])};
        // A6xx gen2 does not have NDRANGE_7. Rounding a partial tail up
        // could run extra threads outside the destination texture.
        if(local[2]>64||hi(a[3])>65535)return "CS dimensions";
        uint64_t lanes=1,invocations=1;
        for(unsigned k=0;k<3;++k){
            if(!local[k]||local[k]>1024||!groups[k]||groups[k]>65535||
               (last[k]&&last[k]!=local[k]))return "CS grid or partial tail";
            lanes*=local[k];invocations*=uint64_t(local[k])*groups[k];
            if(lanes>1024||invocations>(1ull<<26))return "CS grid budget";
        }
        if(cmd.payload_bytes&&!upload(0))return "CS push constants";
        emit(s,groups,local,done);
        ++dispatches;
        return nullptr;
    }

    void emit(Stream &s,const uint32_t (&g)[3],const uint32_t (&l)[3],uint64_t done) const {
        using namespace nm::pm4;
        const auto wave=r.threadsize_mode?THREAD128:THREAD64;
        const unsigned rounded=(count+3u)&~3u;
        const auto mode=rounded>256?CONSTLEN_512:rounded>192?CONSTLEN_256:
                        rounded>128?CONSTLEN_192:CONSTLEN_128;
        const unsigned shared=r.shared_size_bytes<=2048?1:(r.shared_size_bytes-1)/1024;
        s.cmd(CP_WAIT_FOR_IDLE,{});
        s.reg(A6XX_SP_MODE_CNTL(.constant_demotion_enable=true,.isammode=ISAMMODE_GL));
        s.reg(SP_UPDATE_CNTL(A6XX,.cs_state=true,.cs_uav=true));
        s.reg(SP_CS_CONST_CONFIG(A6XX,.constlen=rounded,.enabled=true));
        s.reg(A6XX_SP_CS_CONFIG(.bindless_tex=bool(r.flags&NM_CS_REFLECT_BINDLESS_TEX),
            .bindless_samp=bool(r.flags&NM_CS_REFLECT_BINDLESS_SAMP),
            .bindless_uav=bool(r.flags&NM_CS_REFLECT_BINDLESS_UAV),
            .bindless_ubo=bool(r.flags&NM_CS_REFLECT_BINDLESS_UBO),.enabled=true));
        s.reg(A6XX_SP_CS_INSTR_SIZE(r.instrlen));
        s.reg(A6XX_SP_CS_CNTL_0(.halfregfootprint=half,.fullregfootprint=full,
            .branchstack=branch,.threadsize=wave,
            .computerrmodeen=bool(r.flags&NM_CS_REFLECT_ROUND_ROBIN),.mergedregs=true));
        s.reg(A6XX_SP_CS_CNTL_1(.shared_size=shared,.constantrammode=mode));
        s.reg(A6XX_SP_CS_BOOLEAN_CF_MASK());
        s.reg(A6XX_SP_CS_PROGRAM_COUNTER_OFFSET());
        s.address(REG_A6XX_SP_CS_BASE,code);
        s.reg(A6XX_SP_CS_PVT_MEM_PARAM(.memsizeperitem=r.pvtmem_size_per_item));
        s.address(REG_A6XX_SP_CS_PVT_MEM_BASE,r.pvtmem_va);
        s.reg(A6XX_SP_CS_PVT_MEM_SIZE(.totalpvtmemsize=r.pvtmem_total_size,
              .perwavememlayout=bool(r.pvtmem_size_per_item&&(r.flags&NM_CS_REFLECT_PVT_PER_WAVE))));
        s.reg(A6XX_SP_CS_PVT_MEM_STACK_OFFSET(.offset=r.pvtmem_total_size));
        s.reg(SP_CS_CONST_CONFIG_0(A6XX,.wgidconstid=r.wgid_constid,.wgsizeconstid=Invalid,
            .wgoffsetconstid=Invalid,.localidregid=r.local_id_regid));
        s.reg(SP_CS_WGE_CNTL(A6XX,.linearlocalidregid=Invalid,.threadsize=wave));
        uint32_t dirty=0;
        for(unsigned i=0;i<std::size(tables);++i){
            if(!tables[i])continue;
            const uint64_t desc=tables[i]|3ull;
            s.address(REG_A6XX_SP_CS_BINDLESS_BASE(i),desc);
            s.address(REG_A6XX_HLSQ_CS_BINDLESS_BASE(i),desc);
            dirty|=1u<<i;
        }
        if(dirty)s.reg(SP_UPDATE_CNTL(A6XX,.cs_bindless=dirty));
        const auto load=CP_LOAD_STATE6_0(.state_type=ST6_SHADER,.state_src=SS6_INDIRECT,
            .state_block=SB6_CS_SHADER,.num_unit=std::min(r.instrlen,spx680::InstructionCache));
        s.cmd(CP_LOAD_STATE6_FRAG,{lo(load.value),lo(code),hi(code)});
        for(unsigned i=0;i<std::size(ubos);++i){
            const auto &u=ubos[i];if(!u.set)continue;
            const auto state=CP_LOAD_STATE6_0(.dst_off=i,.state_type=ST6_UBO,
                .state_src=SS6_DIRECT,.state_block=SB6_CS_SHADER,.num_unit=1);
            s.cmd(CP_LOAD_STATE6_FRAG,{lo(state.value),0,0,A6XX_UBO_0_BASE_LO(lo(u.va)),
                A6XX_UBO_1_BASE_HI(hi(u.va))|A6XX_UBO_1_SIZE(u.units)});
        }
        if(!constants.empty()){
            const auto n=uint32_t(constants.size());
            const auto state=CP_LOAD_STATE6_0(.state_type=ST6_CONSTANTS,.state_src=SS6_DIRECT,
                .state_block=SB6_CS_SHADER,.num_unit=n/4u);
            s.word(pm4_pkt7_hdr(CP_LOAD_STATE6_FRAG,n+3));
            s.word(lo(state.value));s.word(0);s.word(0);
            for(uint32_t w:constants)s.word(w);
        }
        s.cmd(CP_SET_MARKER,{RM6_COMPUTE});
        s.reg(SP_CS_NDRANGE_0(A6XX,.kerneldim=3,.localsizex=l[0]-1,
             .localsizey=l[1]-1,.localsizez=l[2]-1));
        s.reg(SP_CS_NDRANGE_1(A6XX,.globalsize_x=g[0]*l[0]));
        s.reg(SP_CS_NDRANGE_2(A6XX,.globaloff_x=0));
        s.reg(SP_CS_NDRANGE_3(A6XX,.globalsize_y=g[1]*l[1]));
        s.reg(SP_CS_NDRANGE_4(A6XX,.globaloff_y=0));
        s.reg(SP_CS_NDRANGE_5(A6XX,.globalsize_z=g[2]*l[2]));
        s.reg(SP_CS_NDRANGE_6(A6XX,.globaloff_z=0));
        s.reg(SP_CS_KERNEL_GROUP_X(A6XX,.dword=g[0]));
        s.reg(SP_CS_KERNEL_GROUP_Y(A6XX,.dword=g[1]));
        s.reg(SP_CS_KERNEL_GROUP_Z(A6XX,.dword=g[2]));
        s.cmd(CP_EXEC_CS,{0,g[0],g[1],g[2]});
        // SQ2 compute writes go through UCHE, not CCU color/depth. Drain
        // before invalidating, including on back-to-back dispatches.
        s.cmd(CP_WAIT_FOR_IDLE,{});
        s.cmd(CP_EVENT_WRITE,{CACHE_FLUSH_TS,lo(done),hi(done),0x6805c000u+dispatches});
        s.cmd(CP_WAIT_FOR_IDLE,{});s.cmd(CP_WAIT_MEM_WRITES,{});s.cmd(CP_WAIT_FOR_ME,{});
        invalidate(s);
    }
};
} // namespace

namespace nm::pm4 {
NmEmitStatus emit_gen6(const uint8_t *bytes,const NmCommandBatchHeader &h,
                       const IbLimits &limits,SegmentedBatch &out) {
    out={};
    uint32_t ci=0,op=0,format=0,mode=0,layout=0,cc=0,sc=0,cw=0,ch=0,st=0;
    const Stream *stream_ptr=nullptr;
    auto deny=[&](const char *reason){
        if(stream_ptr && !stream_ptr->good)return NM_EMIT_ERR_OUT_OF_CAPACITY;
        std::fprintf(stderr,"SPX Gen6 unsupported: %s\n",reason);
#if defined(__APPLE__) && defined(NM_SPX_GEN6)
        // WindowServer has no terminal. Keep the first errors queryable
        // without exposing buffer contents, pointers, or render data.
        static std::atomic<unsigned> reports{0};
        if(reports.fetch_add(1,std::memory_order_relaxed)<24)
            os_log_error(OS_LOG_DEFAULT,"SPX Gen6 refused %{public}s ci=%u op=%u fmt=%u layout=%u mode=%u cc=%u sc=%u w=%u h=%u st=%u cmds=%u fences=%u",
                         reason,ci,op,format,layout,mode,cc,sc,cw,ch,st,h.command_count,h.fence_count);
#else
        (void)ci;(void)op;(void)format;(void)layout;(void)mode;(void)cc;(void)sc;(void)cw;(void)ch;(void)st;
#endif
        return NM_EMIT_ERR_UNSUPPORTED_FEATURE;
    };
    const uint64_t done=limits.lrz_scratch_va;
    if(h.backend_kind!=NM_BACKEND_XNU_ADRENO || !limits.skip_reloc_tables ||
       !limits.max_segments || limits.max_dwords_per_ib<512 ||
       limits.lrz_scratch_bytes!=Page || (done&4095) || done<0x100000000ull ||
       done>0x200000000ull-Page || limits.oq_scratch_va || h.fence_count ||
       h.command_count>MaxCommands || h.resource_count>8192)
        return deny("batch contract");
    auto resource=[&](uint64_t va,uint64_t length,uint32_t align,bool write=false,uint32_t layout=NM_LAYOUT_LINEAR) {
        if(!length || va<0x100000000ull || va>=0x200000000ull ||
           va%align || length>0x200000000ull-va || (va<done+Page && va+length>done))return false;
        for(uint32_t j=0;j<h.resource_count;++j) {
            NmResourceDescriptor d{};
            std::memcpy(&d,bytes+h.resources_offset+size_t(j)*sizeof(d),sizeof(d));
            const auto &a=d.gpu_addr;
            if(va>=a.va && va-a.va<=a.size_bytes && length<=a.size_bytes-(va-a.va) &&
               d.layout==layout && (d.visibility.gpu_access_mask & (write?2:1)))return true;
        }
        return false;
    };
    const bool log=std::getenv("NM_SPX_TRACE_BATCH")!=nullptr;
    // Produce a single ordered IB and publish only on success. No hidden splits.
    const size_t cap=std::min<size_t>({limits.max_dwords_per_ib,MaxIbWords,
                                         size_t(32768u)+size_t(h.command_count)*640u});
    std::vector<uint32_t> storage(cap);
    Stream s{storage.data(),cap};
    stream_ptr=&s;
    Frame fb{};Depth depth{};NmVertexInputPayload vertex{};
    Pipeline p{};
    uint64_t rt=0,vs=0,fs=0,table[4]={},tableBytes[4]={};
    uint32_t draws=0,passes=0,copies=0,clears=0,blends=0,tex=0,syncs=0;
    Gen6Compute cs{};
    bool active=false,dirty=false,haveViewport=false,hasActiveColor=false;
    uint32_t dynBlendColor[4]{0,0,0,0};
    uint32_t dynCull=NM_CULL_NONE;
    bool dynFrontCW=false,dynPolyOffset=false,dynDepthClipClamp=false,dynNeg1To1=false,dynVpXformDisable=false;
    float dynBias=0.f,dynSlope=0.f,dynClamp=0.f;
    bool haveDynCull=false,haveDynClip=false;
    uint32_t pipeClipMask=0,pipeClip0Loc=255,pipeClip1Loc=255;
    NmViewportScissorPayload view{};
    struct Constant { unsigned stage,off,n; const uint8_t *data; uint32_t size; uint64_t va; };
    std::vector<Constant> constants;
    struct Uniform { uint64_t va; uint32_t units; bool set; };
    Uniform ubos[2][16]{};
    auto emit_ubos=[&](){
        for(unsigned st=0;st<2;st++)for(unsigned slot=0;slot<16;slot++){
            const auto &u=ubos[st][slot];if(!u.set)continue;
            const auto state=CP_LOAD_STATE6_0(.dst_off=slot,.state_type=ST6_UBO,
                .state_src=SS6_DIRECT,.state_block=st?SB6_FS_SHADER:SB6_VS_SHADER,.num_unit=1);
            s.cmd(st?CP_LOAD_STATE6_FRAG:CP_LOAD_STATE6_GEOM,
                  {lo(state.value),0,0,A6XX_UBO_0_BASE_LO(lo(u.va)),
                   A6XX_UBO_1_BASE_HI(hi(u.va))|A6XX_UBO_1_SIZE(u.units)});
        }
    };
    auto emit_constants=[&](){
        for(const auto &c:constants){
            if(c.off+c.n>(c.stage==0?p.vs_const:p.ps_const))return false;
            auto opcode=c.stage==0?CP_LOAD_STATE6_GEOM:CP_LOAD_STATE6_FRAG;
            auto state=CP_LOAD_STATE6_0(.dst_off=c.off,.state_type=ST6_CONSTANTS,
                .state_src=c.va?SS6_INDIRECT:SS6_DIRECT,
                .state_block=c.stage==0?SB6_VS_SHADER:SB6_FS_SHADER,.num_unit=c.n);
            s.word(pm4_pkt7_hdr(opcode,3+(c.va?0:c.n*4)));
            s.word(lo(state.value));s.word(lo(c.va));s.word(hi(c.va));
            if(!c.va)for(unsigned k=0;k<c.n*16;k+=4){
                uint32_t word=0;
                if(k<c.size)std::memcpy(&word,c.data+k,std::min(4u,c.size-k));
                s.word(word);
            }
        }
        return s.good;
    };
    auto copy=[&](uint64_t src,uint64_t dst,uint32_t width,uint32_t height,uint32_t sp,uint32_t dp){
        if(!width||!height||height>MaxPixels||(width>65536 && (height!=1||width>(64u<<20)))||width%4||sp<width||dp<width||sp%4||dp%4)return false;
        const uint64_t sn=uint64_t(height-1)*sp+width,dn=uint64_t(height-1)*dp+width;
        if(!resource(src,sn,4)||!resource(dst,dn,4,true)||(src<dst+dn && dst<src+sn))return false;
        s.cmd(CP_WAIT_FOR_IDLE,{});s.cmd(CP_WAIT_MEM_WRITES,{});s.cmd(CP_WAIT_FOR_ME,{});
        if(sp==width && dp==width) {
            uint64_t remaining=uint64_t(width)*height;
            while(remaining&&s.good){
                uint32_t n=uint32_t(std::min<uint64_t>(remaining,64u*1024u));
                s.cmd(CP_MEMCPY,{n/4,lo(src),hi(src),lo(dst),hi(dst)});
                src+=n;dst+=n;remaining-=n;
            }
        } else {
            for(uint32_t y=0;y<height && s.good;y++,src+=sp,dst+=dp)
                s.cmd(CP_MEMCPY,{width/4,lo(src),hi(src),lo(dst),hi(dst)});
        }
        s.cmd(CP_WAIT_MEM_WRITES,{});s.cmd(CP_WAIT_FOR_ME,{});s.cmd(CP_WAIT_FOR_IDLE,{});
        invalidate(s); ++copies;
        return s.good;
    };
    for(uint32_t i=0;i<h.command_count;i++) {
        if(!s.good)return NM_EMIT_ERR_OUT_OF_CAPACITY;
        NmCommandRecord cmd{};
        std::memcpy(&cmd,bytes+h.commands_offset+size_t(i)*sizeof(cmd),sizeof(cmd));
        ci=i;op=cmd.opcode;
        const uint8_t *payload=bytes+h.payload_offset+cmd.payload_offset;
        auto get=[&](auto &v){if(cmd.payload_bytes<sizeof(v))return false;
            std::memcpy(&v,payload,sizeof(v));return true;};
        const auto *a=cmd.inline_args;
        if(log)std::fprintf(stderr,"SPX NMCB %u op=%u payload=%u refs=%u\n",i,cmd.opcode,cmd.payload_bytes,cmd.resource_count);
        if(cmd.opcode==NM_CMD_NOP)continue;
        if(cmd.opcode==NM_CMD_BARRIER){
            if(dirty){depth.flush(s,done);if(hasActiveColor)flush_color(s,done);dirty=false;}
            invalidate(s);continue;
        }
        if(cmd.opcode==NM_CMD_WAIT_FENCE || cmd.opcode==NM_CMD_SIGNAL_FENCE){
            if(cmd.payload_bytes)return deny("fence payload");
            const bool isWait=(cmd.opcode==NM_CMD_WAIT_FENCE);
            if(!a[0]){
                if(active && dirty){depth.flush(s,done);if(hasActiveColor)flush_color(s,done);dirty=false;}
                s.cmd(CP_WAIT_FOR_IDLE,{});
                if(isWait)invalidate(s);
                s.cmd(CP_WAIT_FOR_ME,{});
                ++syncs;continue;
            }
            if(active||(a[0]&7ull))return deny("event args");
            if(isWait){
                if(!resource(a[0],8,8,false))return deny("event lease");
                if(a[2]&1ull){
                    if(a[1]>UINT32_MAX)return deny("event wait64");
                    s.cmd(CP_WAIT_REG_MEM,{CP_WAIT_REG_MEM_0_FUNCTION(WRITE_GE)|CP_WAIT_REG_MEM_0_POLL(POLL_MEMORY),
                                           lo(a[0]),hi(a[0]),lo(a[1]),0xffffffffu,16u});
                }
                s.cmd(CP_WAIT_FOR_IDLE,{});invalidate(s);s.cmd(CP_WAIT_FOR_ME,{});
            }else{
                if(!resource(a[0],8,8,true))return deny("event lease");
                s.cmd(CP_WAIT_FOR_IDLE,{});
                s.cmd(CP_MEM_WRITE,{lo(a[0]),hi(a[0]),lo(a[1]),hi(a[1])});
                s.cmd(CP_WAIT_MEM_WRITES,{});s.cmd(CP_WAIT_FOR_ME,{});
            }
            ++syncs;continue;
        }
        if(!active && cmd.opcode==NM_CMD_BLIT_FILL_BUFFER){
            if(cmd.payload_bytes||!a[0]||!a[1]||a[1]>(64u<<20)||!resource(a[0],a[1],1,true))
                return deny("fill buffer");
            const bool aligned32=((a[0]|a[1])&3ull)==0ull;
            const uint32_t pat=lo(a[2]);
            const uint32_t fillByte=pat&255u;
            uint64_t cur=a[0],rem=a[1];
            while(rem && s.good){
                const uint64_t base=cur&~63ull;
                const uint32_t offBytes=uint32_t(cur&63ull);
                uint32_t x=0,w=0,ht=1,pitch=0;
                a6xx_format afmt=aligned32?FMT6_32_UINT:FMT6_8_UINT;
                a6xx_2d_ifmt aifmt=aligned32?R2D_INT32:R2D_INT8;
                uint32_t clr[4]{};
                if(aligned32){
                    x=offBytes/4u;
                    const uint32_t remDw=uint32_t(rem/4ull);
                    if(x==0 && remDw>=1024u){w=1024u;ht=std::min<uint32_t>(remDw/1024u,4096u);pitch=4096u;}
                    else if(x>0 && remDw>=1024u){w=16u-x;ht=1u;pitch=64u;}
                    else{w=std::min<uint32_t>(remDw,2048u);ht=1u;pitch=((x+w)*4u+63u)&~63u;}
                    clr[0]=pat;
                    cur+=uint64_t(w)*ht*4ull;rem-=uint64_t(w)*ht*4ull;
                }else{
                    x=offBytes;
                    if(x==0 && rem>=4096ull){w=4096u;ht=uint32_t(std::min<uint64_t>(rem/4096ull,4096ull));pitch=4096u;}
                    else if(x>0 && rem>=4096ull){w=64u-x;ht=1u;pitch=64u;}
                    else{w=uint32_t(std::min<uint64_t>(rem,8192ull));ht=1u;pitch=(x+w+63u)&~63u;}
                    clr[0]=clr[1]=clr[2]=clr[3]=fillByte;
                    cur+=uint64_t(w)*ht;rem-=uint64_t(w)*ht;
                }
                s.cmd(CP_WAIT_FOR_IDLE,{});s.cmd(CP_SET_MARKER,{12});
                s.reg(RB_CCU_CNTL(A6XX,.color_offset=4*65536));
                s.reg(A6XX_RB_A2D_PIXEL_CNTL());
                s.reg(A6XX_RB_A2D_BLT_CNTL(.solid_color=true,.color_format=afmt,.scissor=true,.mask=15,.ifmt=aifmt));
                s.reg(GRAS_A2D_BLT_CNTL(A6XX,.solid_color=true,.color_format=afmt,.scissor=true,.mask=15,.ifmt=aifmt));
                s.reg(SP_A2D_OUTPUT_INFO(A6XX,.ifmt_type=OUTPUT_IFMT_2D_UINT,.color_format=afmt,.mask=15));
                s.reg(A6XX_RB_A2D_DEST_BUFFER_INFO(.color_format=afmt,.tile_mode=TILE6_LINEAR));
                s.address(REG_A6XX_RB_A2D_DEST_BUFFER_BASE,base);
                s.reg(A6XX_RB_A2D_DEST_BUFFER_PITCH(pitch));
                s.reg(GRAS_A2D_DEST_TL(A6XX,.x=x,.y=0));
                s.reg(GRAS_A2D_DEST_BR(A6XX,.x=x+w-1,.y=ht-1));
                s.word(pm4_pkt4_hdr(REG_A6XX_RB_A2D_CLEAR_COLOR_DW0,4));
                for(uint32_t v:clr)s.word(v);
                s.cmd(CP_WAIT_FOR_IDLE,{});s.cmd(CP_BLIT,{3});
            }
            flush_color(s,done);invalidate(s);++clears;continue;
        }
        if(!active && cmd.opcode==NM_CMD_BLIT_CLEAR_TEXTURE){
            if(cmd.payload_bytes)return deny("clear texture payload");
            const uint64_t dstVa=a[0];
            const uint32_t tw=lo(a[1]),th=hi(a[1]);
            const uint32_t stride=lo(a[2]);
            const uint16_t fmt=uint16_t((a[2]>>32)&0xffffu);
            const uint16_t lay=uint16_t((a[2]>>48)&0xffffu);
            format=fmt;layout=lay;cw=tw;ch=th;st=stride;
            const auto rf=render_format(fmt);
            if(!rf.bytes||lay!=NM_LAYOUT_LINEAR||!tw||tw>MaxPixels||!th||th>MaxPixels||
               stride<tw*rf.bytes||(stride&63u)||stride>65536||
               !resource(dstVa,uint64_t(stride)*th,64,true))return deny("clear texture");
            const uint32_t cbits[4]={lo(a[3]),hi(a[3]),lo(a[4]),hi(a[4])};
            if(!clear_color(s,{tw,th,stride,fmt},dstVa,done,cbits))return deny("clear texture");
            ++clears;continue;
        }
        if(!active && cmd.opcode==NM_CMD_BLIT_COPY_BUFFER){
            if(cmd.payload_bytes||!a[2]||a[2]>(64u<<20)||a[3]>=h.resource_count||a[4]>=h.resource_count)
                return deny("buffer copy arguments");
            // Staging before a pass must be confined to the two advertised
            // resources, even where several tables occupy the same BO.
            for(unsigned side=0;side<2;++side){
                NmResourceDescriptor d{};
                std::memcpy(&d,bytes+h.resources_offset+a[3+side]*sizeof(d),sizeof(d));
                if(d.layout!=NM_LAYOUT_LINEAR||!(d.visibility.gpu_access_mask&(1u<<side))||
                   a[side]<d.gpu_addr.va||a[2]>d.gpu_addr.size_bytes||
                   a[side]-d.gpu_addr.va>d.gpu_addr.size_bytes-a[2])return deny("buffer copy resource");
            }
            if(!copy(a[0],a[1],lo(a[2]),1,lo(a[2]),lo(a[2])))return deny("buffer copy");
            continue;
        }
        if(!active && cmd.opcode==NM_CMD_BLIT_COPY_TEXTURE){
            // Whole-origin, same-format, linear only. Never interpret
            // region or compressed metadata as a zero-origin transfer.
            auto fmt=uint16_t(a[4]);
            const uint32_t bpp=copy_bytes_per_texel(fmt);
            if(cmd.payload_bytes||hi(a[4])||uint16_t(a[4]>>16)!=fmt||!bpp||
               lo(a[2])>MaxPixels||!copy(a[0],a[1],lo(a[2])*bpp,
                                        hi(a[2]),lo(a[3]),hi(a[3])))return deny("texture copy");
            continue;
        }
        if(!active && (cmd.opcode==NM_CMD_BLIT_COPY_BUFFER_TO_TEXTURE ||
                       cmd.opcode==NM_CMD_BLIT_COPY_TEXTURE_TO_BUFFER)){
            NmBufferTextureCopyPayload c{};
            if(!get(c))return deny("copy payload");
            format=c.pixel_format;layout=c.tex_layout;cw=c.tex_width;ch=c.tex_height;
            st=c.tex_bytes_per_row;mode=c.copy_width;cc=c.copy_height;sc=c.buf_bytes_per_row;
            const uint32_t bpp=copy_bytes_per_texel(c.pixel_format);
            if(!bpp)return deny("copy format");
            if(c.tex_layout!=NM_LAYOUT_LINEAR)return deny("copy layout");
            if(!c.tex_width||c.tex_width>MaxPixels||!c.tex_height||c.tex_height>MaxPixels||
               !c.copy_width||!c.copy_height||
               uint64_t(c.origin_x)+c.copy_width>c.tex_width||
               uint64_t(c.origin_y)+c.copy_height>c.tex_height)return deny("copy dims");
            if(c.tex_bytes_per_row<uint64_t(c.tex_width)*bpp)return deny("copy stride");
            const uint64_t rowBytes=uint64_t(c.copy_width)*bpp;
            if(rowBytes>UINT32_MAX)return deny("copy size");
            const uint64_t offset=uint64_t(c.origin_y)*c.tex_bytes_per_row+uint64_t(c.origin_x)*bpp;
            const uint64_t size=uint64_t(c.copy_height-1)*c.tex_bytes_per_row+rowBytes;
            if(offset+size>c.tex_size_bytes || c.tex_va>UINT64_MAX-offset)return deny("copy size");
            const uint32_t bufPitch=(c.copy_height==1 && c.buf_bytes_per_row==0)?uint32_t(rowBytes):c.buf_bytes_per_row;
            const uint64_t t=c.tex_va+offset;
            const bool read=cmd.opcode==NM_CMD_BLIT_COPY_TEXTURE_TO_BUFFER;
            if(log)std::fprintf(stderr,"Gen6 copy %ux%u fmt=%u bufPitch=%u texPitch=%u texSize=%llu read=%d\n",
                 c.copy_width,c.copy_height,c.pixel_format,bufPitch,c.tex_bytes_per_row,
                 (unsigned long long)c.tex_size_bytes,int(read));
            if(!copy(read?t:c.buf_va,read?c.buf_va:t,uint32_t(rowBytes),c.copy_height,
                     read?c.tex_bytes_per_row:bufPitch,read?bufPitch:c.tex_bytes_per_row))
                return deny("copy mapping");
            continue;
        }
        if(!active && cs.handles(cmd)){
            if(const char *why=cs.encode(s,cmd,payload,bytes,h,resource,done))return deny(why);
            continue;
        }
        if(!active && cmd.opcode!=NM_CMD_BEGIN_PASS)return deny("pass boundaries");
        switch(cmd.opcode){
        case NM_CMD_BEGIN_PASS:{
            NmRenderPassBeginPayload rp{};
            if(active)return deny("nested begin");
            if(!get(rp))return deny("short begin");
            ++passes;
            format=rp.colors[0].pixel_format;layout=rp.colors[0].layout;mode=rp.render_mode;
            cc=rp.color_count;sc=rp.sample_count;cw=rp.colors[0].width;ch=rp.colors[0].height;st=rp.colors[0].stride_bytes;
            if(rp.color_count>4||rp.has_depth_stencil>1)return deny("color count");
            if(!rp.color_count && !rp.has_depth_stencil)return deny("color count");
            if(rp.render_mode!=NM_RENDER_MODE_SYSMEM)return deny("render mode");
            if(rp.sample_count!=1)return deny("sample count");
            if(!rp.render_width||!rp.render_height||rp.render_width>MaxPixels||rp.render_height>MaxPixels)return deny("color dims");
            fb={};fb.width=rp.render_width;fb.height=rp.render_height;fb.color_count=rp.color_count;
            uint64_t cext[4]{};
            unsigned activeColors=0;
            uint64_t firstActiveVa=0;
            for(unsigned m=0;m<rp.color_count;++m){
                const auto &c=rp.colors[m];
                if(c.pixel_format==NM_FMT_NONE && c.va==0)continue;
                format=c.pixel_format;layout=c.layout;cw=c.width;ch=c.height;st=c.stride_bytes;
                if(log)std::fprintf(stderr,"SPX RT[%u] %ux%u pitch=%u fmt=%u layout=%u mode=%u load=%u store=%u samples=%u\n",
                    m,rp.render_width,rp.render_height,c.stride_bytes,c.pixel_format,c.layout,rp.render_mode,c.load_action,c.store_action,rp.sample_count);
                if(!color_format(c.pixel_format))return deny("color format");
                if(c.layout!=NM_LAYOUT_LINEAR)return deny("color layout");
                if(c.width<rp.render_width||c.height<rp.render_height||c.width>MaxPixels||c.height>MaxPixels)return deny("color dims");
                if(c.stride_bytes<c.width*render_format(c.pixel_format).bytes||c.stride_bytes%64||c.stride_bytes>65536)return deny("color stride");
                const uint64_t extent=uint64_t(c.stride_bytes)*c.height;
                if(extent>c.size_bytes)return deny("color extent");
                if(c.load_action>NM_LOAD_ACTION_CLEAR||c.store_action>NM_STORE_ACTION_STORE)return deny("color actions");
                if(!resource(c.va,extent,64,true))return deny("color lease");
                for(unsigned prev=0;prev<m;++prev){
                    if(fb.colors[prev].va && c.va<fb.colors[prev].va+cext[prev] && fb.colors[prev].va<c.va+extent)
                        return deny("color overlap");
                }
                fb.colors[m]={c.va,c.stride_bytes,c.pixel_format};
                cext[m]=extent;
                if(!activeColors)firstActiveVa=c.va;
                ++activeColors;
            }
            if(!activeColors && !rp.has_depth_stencil)return deny("color count");
            fb.pitch=fb.colors[0].pitch;fb.format=fb.colors[0].format;
            hasActiveColor=(activeColors>0);
            depth={};vertex={};
            auto check_s8_plane=[&](const NmRenderPassAttachmentDesc &sz,uint32_t &outLayer,
                                    unsigned &outLoad,unsigned &outStore)->const char *{
                if(sz.layout!=NM_LAYOUT_TILED_6_3||sz.pixel_format!=NM_FMT_STENCIL8||sz.sample_count!=1||
                   sz.width<fb.width||sz.height<fb.height||sz.width>MaxPixels||sz.height>MaxPixels||
                   sz.stride_bytes<sz.width||sz.stride_bytes>16384||sz.stride_bytes%128||
                   (sz.flags && (!(sz.flags&NM_ATT_FLAG_HAS_STENCIL_ACTIONS)||(sz.flags&~31u)))||
                   sz.load_action>NM_LOAD_ACTION_CLEAR||sz.store_action>NM_STORE_ACTION_STORE)
                    return "S8 layout";
                outLoad=sz.flags?(sz.flags>>NM_ATT_FLAG_STENCIL_LOAD_SHIFT)&NM_ATT_FLAG_STENCIL_LOAD_MASK:sz.load_action;
                outStore=sz.flags?(sz.flags>>NM_ATT_FLAG_STENCIL_STORE_SHIFT)&NM_ATT_FLAG_STENCIL_STORE_MASK:sz.store_action;
                if(outLoad>NM_LOAD_ACTION_CLEAR||outStore>NM_STORE_ACTION_STORE)return "S8 actions";
                // FDL6 cpp=1: 128B pitch, 32 rows/tile group, 4K base.
                outLayer=sz.stride_bytes*((sz.height+31u)&~31u);
                if((sz.array_pitch_bytes && sz.array_pitch_bytes!=outLayer)||outLayer>sz.size_bytes||
                   !resource(sz.va,outLayer,4096,true,NM_LAYOUT_TILED_6_3)||
                   !resource(sz.va,outLayer,4096,false,NM_LAYOUT_TILED_6_3))return "S8 extent";
                for(unsigned m=0;m<fb.color_count;++m){
                    if(fb.colors[m].va && sz.va<fb.colors[m].va+cext[m] && fb.colors[m].va<sz.va+outLayer)
                        return "S8 extent";
                }
                // Require the same lease for reads and writes. A nearby
                // D32 plane or a separate view cannot authorize S8 access.
                bool mapped=false;
                for(uint32_t j=0;j<h.resource_count;++j){
                    NmResourceDescriptor d{};
                    std::memcpy(&d,bytes+h.resources_offset+size_t(j)*sizeof(d),sizeof(d));
                    if(d.gpu_addr.va==sz.va&&d.gpu_addr.size_bytes>=outLayer&&
                       d.layout==NM_LAYOUT_TILED_6_3&&d.pixel_format==NM_FMT_STENCIL8&&
                       d.width==sz.width&&d.height==sz.height&&d.stride_bytes==sz.stride_bytes&&
                       (d.visibility.gpu_access_mask&3u)==3u){mapped=true;break;}
                }
                return mapped?nullptr:"S8 lease";
            };
            if(rp.has_depth_stencil && rp.depth_stencil.pixel_format==NM_FMT_STENCIL8){
                const auto &z=rp.depth_stencil;
                uint32_t layer=0;unsigned load=0,store=0;
                if(const char *err=check_s8_plane(z,layer,load,store))return deny(err);
                depth.stencilVa=z.va;depth.stencilPitch=z.stride_bytes;depth.stencilLayer=layer;
                depth.hasStencil=true;
                if(load==NM_LOAD_ACTION_CLEAR){
                    if(!clear_s8(s,fb,z.va,z.stride_bytes,done,rp.stencil_clear_value))
                        return deny("S8 clear");
                    ++clears;
                }else if(load==NM_LOAD_ACTION_LOAD){
                    s.cmd(CP_EVENT_WRITE,{0x18});s.cmd(CP_WAIT_FOR_IDLE,{});
                }
            }else if(rp.has_depth_stencil){
                const auto &z=rp.depth_stencil;
                const bool isD16=(z.pixel_format==NM_FMT_DEPTH16_UNORM);
                const bool isD32=(z.pixel_format==NM_FMT_DEPTH32_FLOAT);
                const bool isD32S8=(z.pixel_format==NM_FMT_DEPTH32_FLOAT_STENCIL8);
                const bool hasSepS=(z.flags&NM_ATT_FLAG_HAS_SEPARATE_STENCIL)!=0;
                if(log)std::fprintf(stderr,"Gen6 depth %ux%u pitch=%u fmt=%u layout=%u load=%u store=%u flags=%x size=%llu\n",
                      z.width,z.height,z.stride_bytes,z.pixel_format,z.layout,z.load_action,z.store_action,z.flags,
                      (unsigned long long)z.size_bytes);
                if((!isD16&&!isD32&&!isD32S8)||(isD32S8&&hasSepS)||
                   z.layout!=NM_LAYOUT_TILED_6_3||
                   z.width<fb.width||z.height<fb.height||z.width>MaxPixels||z.height>MaxPixels||
                   z.load_action>NM_LOAD_ACTION_CLEAR||z.store_action>NM_STORE_ACTION_STORE||
                   z.sample_count>1)return deny("depth layout");
                if(!isD32S8 && !hasSepS && (z.flags&NM_ATT_FLAG_HAS_STENCIL_ACTIONS))return deny("depth layout");
                const uint32_t bpp=isD16?2u:4u;
                const uint32_t pitchAlign=isD16?128u:256u;
                const uint32_t heightAlign=isD16?32u:16u;
                if(z.stride_bytes<z.width*bpp||(z.stride_bytes%pitchAlign)||z.stride_bytes>16384)
                    return deny("depth layout");
                const uint64_t depthNeed=uint64_t(z.stride_bytes)*((z.height+heightAlign-1u)&~(heightAlign-1u));
                uint64_t totalNeed=depthNeed;
                uint64_t embStOff=0;NmA740Tiled63Layout embStTiled{};
                if(isD32S8){
                    if(nm_a740_compute_d32s8_stencil_plane(z.width,z.height,z.stride_bytes,1u,&embStOff,&embStTiled)!=NM_EMIT_OK)
                        return deny("D32S8 layout");
                    totalNeed=embStOff+embStTiled.layer_size;
                }
                if(totalNeed>z.size_bytes||!resource(z.va,totalNeed,4096,true,NM_LAYOUT_TILED_6_3)||
                   !resource(z.va,totalNeed,4096,false,NM_LAYOUT_TILED_6_3))return deny("depth extent");
                for(unsigned m=0;m<fb.color_count;++m){
                    if(fb.colors[m].va && z.va<fb.colors[m].va+cext[m] && fb.colors[m].va<z.va+totalNeed)
                        return deny("depth extent");
                }
                depth.va=z.va;depth.pitch=z.stride_bytes;depth.layer=uint32_t(depthNeed);
                depth.depthFmt=isD16?DEPTH6_16:DEPTH6_32;depth.hasDepth=true;
                if(z.load_action==NM_LOAD_ACTION_CLEAR){
                    if(!clear_color(s,{fb.width,fb.height,z.stride_bytes,z.pixel_format},z.va,done,z.clear_value))
                        return deny(isD16?"D16 clear":"D32 clear");
                    ++clears;
                }
                if(isD32S8){
                    const unsigned sLoad=(z.flags&NM_ATT_FLAG_HAS_STENCIL_ACTIONS)
                        ?((z.flags>>NM_ATT_FLAG_STENCIL_LOAD_SHIFT)&NM_ATT_FLAG_STENCIL_LOAD_MASK):z.load_action;
                    const unsigned sStore=(z.flags&NM_ATT_FLAG_HAS_STENCIL_ACTIONS)
                        ?((z.flags>>NM_ATT_FLAG_STENCIL_STORE_SHIFT)&NM_ATT_FLAG_STENCIL_STORE_MASK):z.store_action;
                    if(sLoad>NM_LOAD_ACTION_CLEAR||sStore>NM_STORE_ACTION_STORE)return deny("S8 actions");
                    depth.stencilVa=z.va+embStOff;depth.stencilPitch=embStTiled.pixel_pitch;
                    depth.stencilLayer=embStTiled.layer_size;depth.hasStencil=true;
                    if(sLoad==NM_LOAD_ACTION_CLEAR){
                        if(!clear_s8(s,fb,depth.stencilVa,depth.stencilPitch,done,rp.stencil_clear_value))
                            return deny("S8 clear");
                        ++clears;
                    }else if(sLoad==NM_LOAD_ACTION_LOAD){
                        s.cmd(CP_EVENT_WRITE,{0x18});s.cmd(CP_WAIT_FOR_IDLE,{});
                    }
                }else if(hasSepS){
                    for(unsigned m=0;m<rp.color_count;++m){
                        if(rp.colors[m].flags&NM_ATT_FLAG_HAS_RESOLVE_TARGET)return deny("sep stencil payload");
                    }
                    NmRenderPassAttachmentDesc sep{};
                    if(cmd.payload_bytes!=sizeof(rp)+sizeof(sep))return deny("sep stencil payload");
                    std::memcpy(&sep,payload+sizeof(rp),sizeof(sep));
                    uint32_t sLayer=0;unsigned sLoad=0,sStore=0;
                    if(const char *err=check_s8_plane(sep,sLayer,sLoad,sStore))return deny(err);
                    if(sep.va<z.va+totalNeed && z.va<sep.va+sLayer)return deny("S8 extent");
                    depth.stencilVa=sep.va;depth.stencilPitch=sep.stride_bytes;
                    depth.stencilLayer=sLayer;depth.hasStencil=true;
                    if(sLoad==NM_LOAD_ACTION_CLEAR){
                        if(!clear_s8(s,fb,depth.stencilVa,depth.stencilPitch,done,rp.stencil_clear_value))
                            return deny("S8 clear");
                        ++clears;
                    }else if(sLoad==NM_LOAD_ACTION_LOAD){
                        s.cmd(CP_EVENT_WRITE,{0x18});s.cmd(CP_WAIT_FOR_IDLE,{});
                    }
                }
            }
            vertex={};rt=firstActiveVa;active=true;vs=fs=0;
            std::memset(table,0,sizeof(table));std::memset(tableBytes,0,sizeof(tableBytes));
            p={};constants.clear();std::memset(ubos,0,sizeof(ubos));haveViewport=false;dirty=false;
            std::memset(dynBlendColor,0,sizeof(dynBlendColor));
            dynCull=NM_CULL_NONE;dynFrontCW=false;dynPolyOffset=false;
            dynDepthClipClamp=false;dynNeg1To1=false;dynVpXformDisable=false;
            dynBias=dynSlope=dynClamp=0.f;haveDynCull=haveDynClip=false;
            pipeClipMask=0;pipeClip0Loc=pipeClip1Loc=255;
            for(unsigned m=0;m<fb.color_count;++m){
                if(fb.colors[m].va && rp.colors[m].load_action==NM_LOAD_ACTION_CLEAR){
                    if(!clear_color(s,{fb.width,fb.height,fb.colors[m].pitch,fb.colors[m].format},
                                    fb.colors[m].va,done,rp.colors[m].clear_value))return deny("clear");
                    ++clears;
                }
            }
            break;
        }
        case NM_CMD_BIND_RENDER_PIPELINE:{
            NmRenderPipelinePayload rp{};
            if(!get(rp)||a[2]||a[3]||a[4])return deny("non-inline PSO");
            constexpr size_t offset=sizeof(rp)+sizeof(NmRenderPipelineMrtExtPayload);
            NmRenderPipelineMrtExtPayload mrtExt{};
            NmRenderPipelineLinkageExtPayload l{};
            if(cmd.payload_bytes<offset+sizeof(l))return deny("VPC extension");
            std::memcpy(&mrtExt,payload+sizeof(rp),sizeof(mrtExt));
            std::memcpy(&l,payload+offset,sizeof(l));
            if(log)std::fprintf(stderr,"Gen6 PSO regs=%u/%u blocks=%u/%u c=%u/%u coord=%x ij=%u mrts=%u vary=%u stride=%u flags=%x\n",
                rp.vs_full_regs,rp.fs_full_regs,rp.vs_instrlen,rp.fs_instrlen,rp.vs_constlen_vec4s,rp.fs_constlen_vec4s,
                l.fs_fragcoord_compmask,l.fs_ij_regid[0],mrtExt.mrt_count,rp.num_nonpos_var,rp.vpc_stride,l.flags);
            // VFD destinations are shader registers, not persistent Metal
            // buffer bindings. The frontend re-emits attributes on a bind
            // only if this PSO has vertex attributes. Never replay a prior
            // vertex layout over a new bufferless/vertex-ID shader.
            p={};vertex={};constants.clear();
            pipeClipMask=0;pipeClip0Loc=pipeClip1Loc=255;
            if(!set_pipeline(p,rp,mrtExt,l,fb,depth.active()))return deny("shader or blend");
            if(rp.front_facing_cw>1)return deny("S8 winding or shader reference");
            if(!haveDynCull){dynCull=rp.cull_mode;dynFrontCW=(rp.front_facing_cw!=0);}
            depth.frontCW=dynFrontCW;
            if(depth.hasStencil && l.fs_stencilref_regid!=Invalid)
                return deny("S8 winding or shader reference");
            if(!resource(rp.vs_va,128ull*p.vs_blocks,128)||!resource(rp.fs_va,128ull*p.ps_blocks,128))
                return deny("shader allocation");
            if(cmd.payload_bytes>offset+sizeof(l)){
                NmRenderPipelineExt2Payload e{};
                if(cmd.payload_bytes!=offset+sizeof(l)+sizeof(e))return deny("extended PSO size");
                std::memcpy(&e,payload+offset+sizeof(l),sizeof(e));
                if((e.ext2_flags&NM_EXT2_FLAG_HAS_PSIZE)&&rp.psize_loc==255u)
                    return deny("missing PSIZE location");
                if(e.clip_mask>0xffu||
                   (e.clip_dist_03_loc!=255u && e.clip_dist_03_loc>=rp.vpc_stride)||
                   (e.clip_dist_47_loc!=255u && e.clip_dist_47_loc>=rp.vpc_stride))
                    return deny("clip distance");
                if(e.ext2_flags&(NM_EXT2_FLAG_RASTER_DISCARD|NM_EXT2_FLAG_ALPHA_TO_ONE|
                   NM_EXT2_FLAG_ALPHA_TO_COVERAGE|NM_EXT2_FLAG_LOGIC_OP_ENABLE))return deny("extended raster state");
                pipeClipMask=e.clip_mask;pipeClip0Loc=e.clip_dist_03_loc;pipeClip1Loc=e.clip_dist_47_loc;
                if(!haveDynClip)dynNeg1To1=(e.ext2_flags&NM_EXT2_FLAG_DEPTH_CLIP_NEG1_TO_1)!=0;
                if(e.vs_driver_param_dwords){
                    if(e.vs_driver_param_dwords>4 || e.vs_driver_param_offset_vec4>=rp.vs_constlen_vec4s)
                        return deny("VS draw params");
                    p.dpOffset=e.vs_driver_param_offset_vec4;p.dpWords=e.vs_driver_param_dwords;
                }
                p.vsScratch={e.vs_pvtmem_va,e.vs_pvtmem_size_per_item,e.vs_pvtmem_total_size,
                             bool(e.ext2_flags&NM_EXT2_FLAG_VS_PVT_PER_WAVE)};
                p.psScratch={e.fs_pvtmem_va,e.fs_pvtmem_size_per_item,e.fs_pvtmem_total_size,
                             bool(e.ext2_flags&NM_EXT2_FLAG_FS_PVT_PER_WAVE)};
                if(!p.vsScratch.check(resource)||!p.psScratch.check(resource))return deny("private allocation");
                if(log&&(p.vsScratch.va||p.psScratch.va))
                    std::fprintf(stderr,"Gen6 private item=%u/%u perSP=%u/%u wave=%u/%u\n",
                          p.vsScratch.item,p.psScratch.item,p.vsScratch.perSP,p.psScratch.perSP,
                          unsigned(p.vsScratch.wave),unsigned(p.psScratch.wave));
            }
            vs=rp.vs_va;fs=rp.fs_va;break;
        }
        case NM_CMD_SET_FS_PREFETCH:{
            NmFsPrefetchPayload q{};
            if(!vs||cmd.payload_bytes!=sizeof(q)||!get(q)||q.count>4||
               q.ij_write_disable>1||q.end_of_quad>1||q.reserved)return deny("prefetch payload");
            for(unsigned i=0;i<q.count;++i){
                const auto &c=q.cmds[i];
                if(c.reserved||!valid_prefetch_cmd(c,c.cmd))return deny("prefetch command");
            }
            p.prefetch=q;
            break;
        }
        case NM_CMD_SET_GRAPHICS_BINDLESS:{
            if(a[0]>=4 || !resource(a[1],std::max<uint64_t>(a[2],a[0]?64:128),64))return deny("descriptor allocation");
            table[a[0]]=a[1];tableBytes[a[0]]=a[2];break;
        }
        case NM_CMD_SET_SHADER_UBO:{
            if((a[0]!=0&&a[0]!=4)||a[1]>=16||a[3]>32767ull*16||bool(a[2])!=bool(a[3]))
                return deny("UBO binding");
            // The planner encodes a deliberate unbind as {0,0}. Emit both
            // zero descriptor words; skipping the operation leaks prior data.
            if(!a[3]){ubos[a[0]==4][a[1]]={0,0,true};break;}
            auto units=uint32_t((a[3]+15)/16);
            if(!resource(a[2],units*16,16))return deny("UBO range");
            ubos[a[0]==4][a[1]]={a[2],units,true};
            break;
        }
        case NM_CMD_SET_GRAPHICS_CONSTANTS:{
            if((a[0]!=0 && a[0]!=4)||a[1]>=spx680::MaxConst || !vs || cmd.payload_bytes>spx680::MaxConst*16)return deny("constant stage");
            uint64_t count=cmd.payload_bytes?(cmd.payload_bytes+15u)/16:a[3];
            if(!count||count>spx680::MaxConst-a[1]||(!cmd.payload_bytes &&
                (count%4||a[1]%4||!resource(a[2],count*16,64))))return deny("constant extent");
            Constant cn{unsigned(a[0]),unsigned(a[1]),unsigned(count),payload,cmd.payload_bytes,cmd.payload_bytes?0:a[2]};
            auto found=std::find_if(constants.begin(),constants.end(),[&](const Constant &v){
                return v.stage==cn.stage&&v.off==cn.off&&v.n==cn.n;});
            if(found!=constants.end())*found=cn;
            else if(constants.size()<32)constants.push_back(cn);else return deny("constant count");
            break;
        }
        case NM_CMD_SET_VIEWPORT_SCISSOR:
            if(!get(view) || !viewport(s,fb,view))return deny("viewport");
            haveViewport=true;break;
        case NM_CMD_SET_DEPTH_BIAS:{
            constexpr uint64_t allowed=NM_DEPTH_BIAS_FLAG_POLY_OFFSET_EN|
                NM_DEPTH_BIAS_FLAG_APPLY_CLIP_MODE|NM_DEPTH_BIAS_FLAG_HAS_CULL_STATE|
                (NM_DEPTH_BIAS_CULL_MASK<<NM_DEPTH_BIAS_CULL_SHIFT)|NM_DEPTH_BIAS_FLAG_FRONT_CW|
                NM_DEPTH_BIAS_FLAG_DEPTH_CLIP_NEG1_TO_1|NM_DEPTH_BIAS_FLAG_VP_XFORM_DISABLE;
            if(cmd.payload_bytes||hi(a[2])||a[3]||a[4]||(a[2]&~allowed)||hi(a[1])>1)
                return deny("dynamic raster state");
            const float bias=std::bit_cast<float>(lo(a[0]));
            const float slope=std::bit_cast<float>(hi(a[0]));
            const float clamp=std::bit_cast<float>(lo(a[1]));
            if(!std::isfinite(bias)||!std::isfinite(slope)||!std::isfinite(clamp))
                return deny("dynamic raster state");
            const uint32_t dbFlags=lo(a[2]);
            dynPolyOffset=(dbFlags&NM_DEPTH_BIAS_FLAG_POLY_OFFSET_EN)!=0;
            dynBias=bias;dynSlope=slope;dynClamp=clamp;
            if(dbFlags&NM_DEPTH_BIAS_FLAG_HAS_CULL_STATE){
                const uint32_t c=(dbFlags>>NM_DEPTH_BIAS_CULL_SHIFT)&NM_DEPTH_BIAS_CULL_MASK;
                if(c>NM_CULL_BACK)return deny("dynamic raster state");
                dynCull=c;dynFrontCW=(dbFlags&NM_DEPTH_BIAS_FLAG_FRONT_CW)!=0;haveDynCull=true;
                depth.frontCW=dynFrontCW;
            }
            if(dbFlags&NM_DEPTH_BIAS_FLAG_APPLY_CLIP_MODE){
                dynDepthClipClamp=(hi(a[1])!=0);
                dynNeg1To1=(dbFlags&NM_DEPTH_BIAS_FLAG_DEPTH_CLIP_NEG1_TO_1)!=0;
                dynVpXformDisable=(dbFlags&NM_DEPTH_BIAS_FLAG_VP_XFORM_DISABLE)!=0;
                haveDynClip=true;
            }
            break;
        }
        case NM_CMD_SET_DEPTH_STENCIL_STATE:{
            NmDepthStencilPayload ds{};
            if(!get(ds)||ds.depth_compare_func>7||ds.depth_test_enable>1||ds.depth_write_enable>1)
                return deny("depth state");
            if(log)std::fprintf(stderr,"Gen6 Z enable=%u write=%u compare=%u requested_stencil=%u boundZ=%u boundS=%u\n",
                ds.depth_test_enable,ds.depth_write_enable,ds.depth_compare_func,ds.stencil_enable,
                unsigned(depth.hasDepth),unsigned(depth.hasStencil));
            // Match the upstream Metal emitter: ignore default stencil state
            // if there is no stencil plane. Never touch an unbound attachment.
            if(depth.hasStencil){
                if(!valid_s8_state(ds))return deny("S8 state");
            }else ds.stencil_enable=0;
            if(!depth.hasDepth)ds.depth_test_enable=ds.depth_write_enable=0;
            depth.state=ds;
            break;
        }
        case NM_CMD_SET_VERTEX_BUFFERS:{
            if(!get(vertex)||vertex.attr_count>16||vertex.binding_count>16)return deny("VFD");
            if(log)std::fprintf(stderr,"Gen6 VFD attrs=%u bindings=%u\n",vertex.attr_count,vertex.binding_count);
            break;
        }
        case NM_CMD_SET_BLEND_COLOR:{
            if(cmd.payload_bytes||a[2]||a[3]||a[4])return deny("blend color");
            dynBlendColor[0]=lo(a[0]);dynBlendColor[1]=hi(a[0]);
            dynBlendColor[2]=lo(a[1]);dynBlendColor[3]=hi(a[1]);
            break;
        }
        case NM_CMD_DRAW_INDEXED_PRIMITIVES:
        case NM_CMD_DRAW_PRIMITIVES:{
            const bool indexed=cmd.opcode==NM_CMD_DRAW_INDEXED_PRIMITIVES;
            const uint32_t prim=lo(a[indexed?1:0]);
            const uint32_t first=lo(a[indexed?3:1]);
            const uint32_t count=indexed?lo(a[2]):hi(a[1]);
            const uint32_t instances=indexed?hi(a[2]):lo(a[2]);
            const uint32_t baseInstance=hi(a[indexed?3:2]);
            pc_di_primtype type=DI_PT_NONE;
            uint32_t minCount=3;
            switch(prim){
            case NM_PRIM_POINT_LIST:type=DI_PT_POINTLIST;minCount=1;break;
            case NM_PRIM_LINE_LIST:type=DI_PT_LINELIST;minCount=2;break;
            case NM_PRIM_LINE_STRIP:type=DI_PT_LINESTRIP;minCount=2;break;
            case NM_PRIM_TRIANGLE_LIST:type=DI_PT_TRILIST;minCount=3;break;
            case NM_PRIM_TRIANGLE_STRIP:type=DI_PT_TRISTRIP;minCount=3;break;
            default:break;
            }
            if(!vs||!fs||type==DI_PT_NONE||
               count<minCount||count>1048576||first>1048576-count||!instances||instances>4096||
               baseInstance>1048576-instances)return deny("draw");
            ++draws;
            uint32_t indexSize=0;
            bool restart=true;
            if(indexed){
                if(hi(a[1])>1)return deny("index type");
                indexSize=hi(a[1])?4:2;
                if(a[4]<uint64_t(count)*indexSize||a[4]/indexSize>UINT32_MAX||
                   !resource(a[0],a[4],indexSize))return deny("index range");
                if(cmd.payload_bytes){
                    uint32_t flags=0;
                    if(!get(flags)||flags&~NM_PRIM_RESTART_FLAG_DISABLE)return deny("restart");
                    restart=!(flags&NM_PRIM_RESTART_FLAG_DISABLE);
                }
            }
            if(p.fetch_mask){
                for(unsigned m=0;m<4;++m){
                    if(!(p.fetch_mask&(1u<<m)))continue;
                    if(m>=fb.color_count||!resource(fb.colors[m].va,uint64_t(fb.colors[m].pitch)*fb.height,64))
                        return deny("feedback read");
                }
                if(dirty)flush_color(s,done);
                invalidate(s);
            }
            p.cull_mode=dynCull;p.frontCW=dynFrontCW;p.poly_offset=dynPolyOffset;
            p.depth_bias=dynBias;p.slope_scale=dynSlope;p.depth_bias_clamp=dynClamp;
            p.depth_clip_clamp=dynDepthClipClamp;p.neg1_to_1=dynNeg1To1;p.vp_xform_disable=dynVpXformDisable;
            p.clip_mask=pipeClipMask;p.clip0_loc=pipeClip0Loc;p.clip1_loc=pipeClip1Loc;
            std::copy_n(dynBlendColor,4,p.blend_color);
            depth.frontCW=dynFrontCW;
            framebuffer(s,rt,fb,p);
            depth.bind(s);
            for(unsigned t=0;t<4;++t)p.tables[t]=table[t];
            p.fragment_table=table[1];
            for(unsigned i=0;i<p.prefetch.count;++i){
                const auto &c=p.prefetch.cmds[i];
                const unsigned maxSlot=std::max(c.tex_bindless_id,c.samp_bindless_id);
                const uint64_t need=64ull*(1u+maxSlot);
                if(c.tex_id!=1||c.samp_id!=1||need>tableBytes[1]||
                   !resource(table[1],need,64))return deny("prefetch table");
            }
            program(s,p,vs,fs,table[0]);
            if(!s.good)return NM_EMIT_ERR_OUT_OF_CAPACITY;
            if(log)std::fprintf(stderr,"Gen6 draw=%u vfd=%u psize=%u stride=%u indexed=%d\n",
                         draws,vertex.attr_count,p.link.psize_loc,p.link.stride_in_vpc,int(indexed));
            if(vertex.attr_count||vertex.binding_count){
                if(const char *vfdErr=vertex_input(s,vertex,resource))return deny(vfdErr);
                if(!s.good)return NM_EMIT_ERR_OUT_OF_CAPACITY;
            }
            if(haveViewport&&!viewport(s,fb,view))return deny("viewport");
            if(p.fetch_mask && !feedback(s,fb,p.fetch_mask,done))return deny("feedback descriptor");
            emit_ubos();
            if(!s.good)return NM_EMIT_ERR_OUT_OF_CAPACITY;
            if(!emit_constants())return deny("constant upload");
            if(p.dpWords){
                // IR3_DP_VS is shader-visible, separate from the VFD offsets.
                auto state=CP_LOAD_STATE6_0(.dst_off=p.dpOffset,.state_type=ST6_CONSTANTS,
                     .state_src=SS6_DIRECT,.state_block=SB6_VS_SHADER,.num_unit=1);
                s.cmd(CP_LOAD_STATE6_GEOM,{lo(state.value),0,0,0,first,baseInstance,0});
            }
            if(first)s.reg(A6XX_VFD_INDEX_OFFSET(first));
            s.cmd(CP_WAIT_FOR_ME,{});
            if(baseInstance)s.reg(A6XX_VFD_INSTANCE_START_OFFSET(.dword=baseInstance));
            if(indexed){
                if(restart)s.reg(PC_RESTART_INDEX(A6XX,.pc_restart_index=indexSize==4?0xffffffffu:0xffffu));
                s.reg(PC_CNTL(A6XX,.primitive_restart=restart));
                const auto op=CP_DRAW_INDX_OFFSET_0(.prim_type=type,.source_select=DI_SRC_SEL_DMA,
                     .vis_cull=USE_VISIBILITY,.index_size=indexSize==4?INDEX4_SIZE_32_BIT:INDEX4_SIZE_16_BIT);
                s.cmd(CP_DRAW_INDX_OFFSET,{lo(op.value),instances,count,0,lo(a[0]),hi(a[0]),uint32_t(a[4]/indexSize)});
            }else{
                const auto op=CP_DRAW_INDX_OFFSET_0(.prim_type=type,.source_select=DI_SRC_SEL_AUTO_INDEX,.vis_cull=USE_VISIBILITY);
                s.cmd(CP_DRAW_INDX_OFFSET,{lo(op.value),instances,count});
            }
            bool anyBlend=false;
            for(unsigned m=0;m<p.mrt_count && m<4;++m)if(p.mrts[m].blend)anyBlend=true;
            dirty=true;blends+=anyBlend;tex+=p.fragment_table!=0;
            break;
        }
        case NM_CMD_END_PASS:
            if(dirty){depth.flush(s,done);if(hasActiveColor)flush_color(s,done);}
            if(depth.hasStencil)unbind_s8(s);
            s.cmd(CP_SET_VISIBILITY_OVERRIDE,{0});
            s.cmd(CP_SET_DRAW_STATE,{lo(CP_SET_DRAW_STATE__0(0,.disable_all_groups=true).value),0,0});
            active=false;dirty=false;break;
        default:return deny("opcode");
        }
    }
    if(!s.good)return NM_EMIT_ERR_OUT_OF_CAPACITY;
    if(active || !(draws||copies||clears||cs.dispatches||syncs))return deny("incomplete batch");
    storage.resize(s.n);out.words.swap(storage);
    NmIbSegmentDesc seg{};
    seg.word_count=uint32_t(s.n);
    seg.flags=passes?NM_IB_SEG_CONTAINS_RENDER_PASS:
              (copies||clears)?NM_IB_SEG_CONTAINS_BLIT:0u;
    if(syncs)seg.flags|=NM_IB_SEG_HAS_POST_BARRIER;
    if(cs.dispatches){
        if(!copies&&!clears)seg.flags&=~NM_IB_SEG_CONTAINS_BLIT;
        seg.flags|=NM_IB_SEG_CONTAINS_COMPUTE|NM_IB_SEG_HAS_POST_BARRIER;
    }
    out.segments.push_back(seg);
    if(log)std::fprintf(stderr,"SPX Gen6 passes=%u draws=%u blended=%u fs_tables=%u copies=%u clears=%u words=%zu\n",
                        passes,draws,blends,tex,copies,clears,s.n);
    return NM_EMIT_OK;
}
} // namespace nm::pm4

// SPDX-License-Identifier: BSD-2-Clause-Patent
// Gen6-only NMCB path. Input bounds, checksum and generation were checked
// by nm_command_batch_validate_opts. Do not expose a partial IB on rejection.
namespace {
#include "pm4_a740/vertex_format.inc"

// VFD fetch limits come from live registry leases, not the API object's
// reported length alone. Program every active binding again after restore.
template<typename Check>
bool vertex_input(Stream &s,const NmVertexInputPayload &v,const Check &resource) {
    if(v.binding_count>16||v.attr_count>16)return false;
    s.reg(A6XX_VFD_CNTL_0(.fetch_cnt=v.attr_count,.decode_cnt=v.attr_count));
    for(unsigned i=0;i<v.binding_count;++i){
        auto &b=v.bindings[i];
        if(!b.size_bytes||b.size_bytes>UINT32_MAX||b.stride>65535||b.step_function>1||
           !resource(b.va,b.size_bytes,1))return false;
        s.address(REG_A6XX_VFD_VERTEX_BUFFER_BASE(i),b.va);
        s.reg(A6XX_VFD_VERTEX_BUFFER_SIZE(i,.dword=uint32_t(b.size_bytes)));
        s.reg(A6XX_VFD_VERTEX_BUFFER_STRIDE(i,.dword=b.stride));
    }
    for(unsigned i=0;i<v.attr_count;++i){
        auto &a=v.attrs[i];
        if(a.buffer_index>=v.binding_count||a.offset>4095||(a.dst_regid&~0xfffu))return false;
        auto &b=v.bindings[a.buffer_index];
        if(a.offset>=b.size_bytes)return false;
        bool fp=true;uint32_t mask=0;
        a3xx_color_swap swap=WZYX;
        auto fmt=map_vertex_format(a.vertex_format,fp,mask,swap);
        if(fmt==FMT6_NONE)return false;
        unsigned reg=a.dst_regid&255u;
        if(reg>Invalid)return false;
        if(a.dst_regid>>8)mask=a.dst_regid>>8;
        if(reg==Invalid)mask=0;
        s.reg(A6XX_VFD_FETCH_INSTR_INSTR(i,.idx=a.buffer_index,.offset=a.offset,
              .instanced=bool(b.step_function),.format=fmt,.swap=swap,.unk30=true,._float=fp));
        s.reg(A6XX_VFD_FETCH_INSTR_STEP_RATE(i,.dword=1));
        s.reg(A6XX_VFD_DEST_CNTL_INSTR(i,.writemask=mask,.regid=reg));
    }
    return s.good;
}

// Passes and draws are records in the same bounded command table. A
// desktop transaction can exceed 32 passes and 256 draws without filling
// the IB. Keep the command/resource limits and check every emitted word.
constexpr uint32_t MaxCommands=4096;
constexpr uint32_t MaxPixels=4096;
bool color_format(uint32_t fmt) {return render_format(fmt).bytes!=0;}
bool set_blend(Pipeline &p,const NmRenderPipelinePayload &rp) {
    if(rp.color_write_mask>15 || rp.blend_enable>1)return false;
    p.mask=rp.color_write_mask;
    p.blend=rp.blend_enable!=0;
    if(!p.blend)return true;
    constexpr adreno_rb_blend_factor factors[]={FACTOR_ZERO,FACTOR_ONE,FACTOR_SRC_COLOR,
        FACTOR_ONE_MINUS_SRC_COLOR,FACTOR_SRC_ALPHA,FACTOR_ONE_MINUS_SRC_ALPHA,FACTOR_DST_COLOR,
        FACTOR_ONE_MINUS_DST_COLOR,FACTOR_DST_ALPHA,FACTOR_ONE_MINUS_DST_ALPHA};
    constexpr a3xx_rb_blend_opcode ops[]={BLEND_DST_PLUS_SRC,BLEND_SRC_MINUS_DST,BLEND_DST_MINUS_SRC,
                                        BLEND_MIN_DST_SRC,BLEND_MAX_DST_SRC};
    if(std::max({rp.src_rgb_factor,rp.dst_rgb_factor,rp.src_alpha_factor,rp.dst_alpha_factor})>=std::size(factors)
       || std::max(rp.rgb_blend_op,rp.alpha_blend_op)>=std::size(ops))return false;
    p.src_rgb=factors[rp.src_rgb_factor];p.dst_rgb=factors[rp.dst_rgb_factor];
    p.src_a=factors[rp.src_alpha_factor];p.dst_a=factors[rp.dst_alpha_factor];
    p.rgb_op=ops[rp.rgb_blend_op];p.a_op=ops[rp.alpha_blend_op];
    return true;
}

bool set_pipeline(Pipeline &p,const NmRenderPipelinePayload &rp,
                  const NmRenderPipelineLinkageExtPayload &linkage) {
    if(rp.sample_count!=1||rp.fill_mode||rp.cull_mode||(rp.fs_flags&0xfe01u)||(rp.vs_flags&1u)||
       !rp.vs_instrlen||!rp.fs_instrlen||rp.vs_instrlen>spx680::MaxBlocks||rp.fs_instrlen>spx680::MaxBlocks||
       rp.vs_full_regs>63||rp.fs_full_regs>63||rp.vs_half_regs||rp.fs_half_regs||
       rp.vs_branchstack>63||rp.fs_branchstack>63||!rp.vpc_stride||rp.vpc_stride>128||
       rp.pos_loc+uint64_t(4)>rp.vpc_stride||rp.num_nonpos_var>124||!rp.vs_out_count||
       rp.vs_out_count>32||rp.vfd_vertex_regid>Invalid||rp.vfd_instance_regid>Invalid||
       rp.ps_output_regid>=Invalid||rp.vs_constlen_vec4s>spx680::MaxConst||rp.fs_constlen_vec4s>spx680::MaxConst||
       linkage.fs_fragcoord_compmask>15||linkage.fs_coord_xy_regid>Invalid||
       linkage.fs_coord_zw_regid>Invalid||linkage.flags&(NM_LINK_FLAG_SAMPLE_SHADING|
       NM_LINK_FLAG_DUAL_SRC_BLEND|NM_LINK_FLAG_FRAG_FACE))return false;
    if(rp.psize_loc!=255u&&(rp.psize_loc>=rp.vpc_stride ||
       (rp.psize_loc>=rp.pos_loc&&rp.psize_loc<rp.pos_loc+4u)))return false;
    if(!set_blend(p,rp))return false;
    p.vs_blocks=rp.vs_instrlen;p.ps_blocks=rp.fs_instrlen;
    p.vs_full=rp.vs_full_regs;p.ps_full=rp.fs_full_regs;
    p.ps_branch=rp.fs_branchstack;p.vs_branch=rp.vs_branchstack;
    p.vs_const=(rp.vs_constlen_vec4s+3u)&~3u;p.ps_const=(rp.fs_constlen_vec4s+3u)&~3u;
    if(p.vs_const+p.ps_const>spx680::MaxConst)return false;
    p.lateZ=linkage.flags&(NM_LINK_FLAG_FS_HAS_KILL|NM_LINK_FLAG_FORCE_LATE_Z);
    p.eoq=linkage.flags&NM_LINK_FLAG_PREFETCH_END_OF_QUAD;
    p.vertex_id=rp.vfd_vertex_regid;p.instance_id=rp.vfd_instance_regid;
    p.color_id=rp.ps_output_regid;p.half=(rp.fs_flags&4)!=0;p.wide=(rp.fs_flags&2)!=0;
    p.fetch=(rp.fs_flags&0x100u)!=0;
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
    const bool depth=fb.format==NM_FMT_DEPTH32_FLOAT;
    const auto color=render_format(fb.format);
    const bool half=color.hw==FMT6_16_16_16_16_FLOAT;
    const bool ten=color.hw==FMT6_10_10_10_2_UNORM_DEST;
    if(!depth&&!color.bytes)return false;
    uint32_t col[4]{};
    for(int i=0;i<4;i++){
        auto f=std::bit_cast<float>(bits[i]);
        if(!std::isfinite(f))return false;
        if(half||ten){
            // RB_A2D accepts half lanes for both FP16 and normalized 10:10:10:2.
            const float val=ten?std::clamp(f,0.f,1.f):f;
            col[i]=std::bit_cast<uint16_t>(static_cast<_Float16>(val));
        }else{
            f=std::clamp(f,0.f,1.f);
            if(color.srgb&&i<3)
                f=f<=0.0031308f?12.92f*f:1.055f*std::pow(f,1.f/2.4f)-0.055f;
            col[i]=uint32_t(std::lround(f*255.f));
        }
    }
    if(depth) {
        const float z=std::bit_cast<float>(bits[0]);
        if(!std::isfinite(z)||z<0 || z>1)return false;
        col[0]=bits[0];col[1]=col[2]=col[3]=0;
    }
    if(color.swap==WXYZ)std::swap(col[0],col[2]);
    const auto fmt=depth?FMT6_32_FLOAT:color.hw;
    const auto ifmt=depth?R2D_FLOAT32:(half||ten)?R2D_FLOAT16:R2D_UNORM8;
    s.cmd(CP_WAIT_FOR_IDLE,{});s.cmd(CP_SET_MARKER,{12});
    s.reg(RB_CCU_CNTL(A6XX,.color_offset=4*65536));
    s.reg(A6XX_RB_A2D_PIXEL_CNTL());
    s.reg(A6XX_RB_A2D_BLT_CNTL(.solid_color=true,.color_format=fmt,.mask=15,.ifmt=ifmt));
    s.reg(GRAS_A2D_BLT_CNTL(A6XX,.solid_color=true,.color_format=fmt,.mask=15,.ifmt=ifmt));
    s.reg(SP_A2D_OUTPUT_INFO(A6XX,.half_precision=half,.color_format=ten?FMT6_16_16_16_16_FLOAT:fmt,.mask=15));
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

// D32F, 4 bytes/texel, non-compressed Gen6 TILE6_3 only. Never
// reinterpret a linear IOSurface, UBWC4 or stencil attachment as depth.
struct Depth {
    uint64_t va=0;
    uint32_t pitch=0,layer=0;
    NmDepthStencilPayload state{};
    void bind(Stream &s) const {
        if(!va)return;
        constexpr adreno_compare_func compare[]={FUNC_NEVER,FUNC_LESS,FUNC_EQUAL,FUNC_LEQUAL,
                                                FUNC_GREATER,FUNC_NOTEQUAL,FUNC_GEQUAL,FUNC_ALWAYS};
        s.reg(RB_DEPTH_BUFFER_INFO(A6XX,.depth_format=DEPTH6_32,.tilemode=TILE6_3));
        s.reg(A6XX_RB_DEPTH_BUFFER_PITCH(.rb_depth_buffer_pitch=pitch));
        s.reg(A6XX_RB_DEPTH_BUFFER_ARRAY_PITCH(.rb_depth_buffer_array_pitch=layer));
        s.address(REG_A6XX_RB_DEPTH_BUFFER_BASE,va);
        s.reg(A6XX_RB_DEPTH_GMEM_BASE(0));
        s.reg(GRAS_SU_DEPTH_BUFFER_INFO(A6XX,.depth_format=DEPTH6_32));
        s.reg(A6XX_RB_DEPTH_CNTL(.z_test_enable=bool(state.depth_test_enable),
              .z_write_enable=bool(state.depth_write_enable),.zfunc=compare[state.depth_compare_func],
              .z_read_enable=bool(state.depth_test_enable)));
        s.reg(GRAS_SU_DEPTH_CNTL(A6XX,.z_test_enable=bool(state.depth_test_enable)));
    }
    void flush(Stream &s,uint64_t done) const {
        if(!va)return;
        s.cmd(CP_WAIT_FOR_IDLE,{});
        s.cmd(CP_EVENT_WRITE,{0x1c,lo(done),hi(done),0x6805d002});
        s.cmd(CP_WAIT_FOR_IDLE,{});s.cmd(CP_WAIT_MEM_WRITES,{});s.cmd(CP_WAIT_FOR_ME,{});
        s.cmd(CP_EVENT_WRITE,{0x18});s.cmd(CP_WAIT_FOR_IDLE,{});
    }
};

bool feedback(Stream &s,Frame fb,uint64_t target,uint64_t scratch){
    // Native linear MRT0 as a non-bindless texture. The queue owns one
    // page; [0,4) holds the CCU event and [64,128) this descriptor.
    NmA740TextureDescParams desc{};
    desc.gpu_va=target; desc.width=fb.width;desc.height=fb.height;
    desc.depth_or_layers=1;desc.stride_bytes=fb.pitch;desc.mip_levels=1;desc.sample_count=1;
    desc.layout=NM_LAYOUT_LINEAR;desc.pixel_format=fb.format;desc.tex_type=NM_A740_TEX_2D;
    uint32_t d[16]{};
    if(nm_a740_pack_texture_descriptor(&desc,d)!=NM_EMIT_OK)return false;
    const auto va=scratch+64;
    s.cmd(CP_WAIT_FOR_IDLE,{});
    s.word(pm4_pkt7_hdr(CP_MEM_WRITE,18));s.word(lo(va));s.word(hi(va));
    for(auto value:d)s.word(value);
    s.cmd(CP_WAIT_MEM_WRITES,{});s.cmd(CP_WAIT_FOR_ME,{});
    const auto load=CP_LOAD_STATE6_0(.state_type=ST6_CONSTANTS,.state_src=SS6_INDIRECT,
        .state_block=SB6_FS_TEX,.num_unit=1);
    s.cmd(CP_LOAD_STATE6_FRAG,{lo(load.value),lo(va),hi(va)});
    s.address(REG_A6XX_SP_PS_TEXMEMOBJ_BASE,va);
    s.reg(A6XX_SP_PS_TSIZE(.sp_ps_tsize=1));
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
} // namespace

namespace nm::pm4 {
NmEmitStatus emit_gen6(const uint8_t *bytes,const NmCommandBatchHeader &h,
                       const IbLimits &limits,SegmentedBatch &out) {
    out={};
    uint32_t ci=0,op=0,format=0,mode=0,layout=0;
    auto deny=[&](const char *reason){
        std::fprintf(stderr,"SPX Gen6 unsupported: %s\n",reason);
#if defined(__APPLE__) && defined(NM_SPX_GEN6)
        // WindowServer has no terminal. Keep the first errors queryable
        // without exposing buffer contents, pointers, or render data.
        static std::atomic<unsigned> reports{0};
        if(reports.fetch_add(1,std::memory_order_relaxed)<24)
            os_log_error(OS_LOG_DEFAULT,"SPX Gen6 refused %{public}s ci=%u op=%u fmt=%u layout=%u mode=%u cmds=%u fences=%u",
                         reason,ci,op,format,layout,mode,h.command_count,h.fence_count);
#else
        (void)ci;(void)op;(void)format;(void)layout;(void)mode;
#endif
        return NM_EMIT_ERR_UNSUPPORTED_FEATURE;
    };
    const uint64_t done=limits.lrz_scratch_va;
    if(h.backend_kind!=NM_BACKEND_XNU_ADRENO || !limits.skip_reloc_tables ||
       !limits.max_segments || limits.max_dwords_per_ib<512 ||
       limits.lrz_scratch_bytes!=Page || (done&4095) || done<0x100000000ull ||
       done>0x200000000ull-Page || limits.oq_scratch_va || h.fence_count ||
       h.command_count>MaxCommands || h.resource_count>4096)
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
    const size_t cap=std::min({limits.max_dwords_per_ib,262144u,32768u+h.command_count*544u});
    std::vector<uint32_t> storage(cap);
    Stream s{storage.data(),cap};
    Frame fb{};Depth depth{};NmVertexInputPayload vertex{};
    Pipeline p{};
    uint64_t rt=0,vs=0,fs=0,table[2]={},tableBytes[2]={};
    uint32_t draws=0,passes=0,copies=0,clears=0,blends=0,tex=0;
    bool active=false,dirty=false,haveViewport=false;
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
            if(dirty){depth.flush(s,done);flush_color(s,done);dirty=false;}
            invalidate(s);continue;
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
            if(cmd.payload_bytes||hi(a[4])||uint16_t(a[4]>>16)!=fmt||!color_format(fmt)||
               lo(a[2])>MaxPixels||!copy(a[0],a[1],lo(a[2])*render_format(fmt).bytes,
                                        hi(a[2]),lo(a[3]),hi(a[3])))return deny("texture copy");
            continue;
        }
        if(!active && (cmd.opcode==NM_CMD_BLIT_COPY_BUFFER_TO_TEXTURE ||
                       cmd.opcode==NM_CMD_BLIT_COPY_TEXTURE_TO_BUFFER)){
            NmBufferTextureCopyPayload c{};
            if(!get(c)||!color_format(c.pixel_format)||c.tex_layout!=NM_LAYOUT_LINEAR||
               !c.tex_width||c.tex_width>MaxPixels||!c.tex_height||c.tex_height>MaxPixels||
               uint64_t(c.origin_x)+c.copy_width>c.tex_width||uint64_t(c.origin_y)+c.copy_height>c.tex_height||
               c.tex_bytes_per_row<c.tex_width*render_format(c.pixel_format).bytes||!c.copy_height||!c.copy_width)return deny("copy extent");
            const uint64_t offset=uint64_t(c.origin_y)*c.tex_bytes_per_row+uint64_t(c.origin_x)*render_format(c.pixel_format).bytes;
            const uint64_t size=uint64_t(c.copy_height-1)*c.tex_bytes_per_row+c.copy_width*render_format(c.pixel_format).bytes;
            if(offset+size>c.tex_size_bytes || c.tex_va>UINT64_MAX-offset)return deny("copy size");
            const uint64_t t=c.tex_va+offset;
            const bool read=cmd.opcode==NM_CMD_BLIT_COPY_TEXTURE_TO_BUFFER;
            if(log)std::fprintf(stderr,"Gen6 copy %ux%u bufPitch=%u texPitch=%u texSize=%llu read=%d\n",
                 c.copy_width,c.copy_height,c.buf_bytes_per_row,c.tex_bytes_per_row,
                 (unsigned long long)c.tex_size_bytes,int(read));
            if(!copy(read?t:c.buf_va,read?c.buf_va:t,c.copy_width*render_format(c.pixel_format).bytes,c.copy_height,
                     read?c.tex_bytes_per_row:c.buf_bytes_per_row,read?c.buf_bytes_per_row:c.tex_bytes_per_row))
                return deny("copy mapping");
            continue;
        }
        if(!active && cmd.opcode!=NM_CMD_BEGIN_PASS)return deny("pass boundaries");
        switch(cmd.opcode){
        case NM_CMD_BEGIN_PASS:{
            NmRenderPassBeginPayload rp{};
            if(active)return deny("nested begin");
            if(!get(rp))return deny("short begin");
            ++passes;
            const auto &c=rp.colors[0];
            format=c.pixel_format;layout=c.layout;mode=rp.render_mode;
            if(log)std::fprintf(stderr,"SPX RT %ux%u pitch=%u fmt=%u layout=%u mode=%u load=%u store=%u samples=%u\n",
                rp.render_width,rp.render_height,c.stride_bytes,c.pixel_format,c.layout,rp.render_mode,c.load_action,c.store_action,rp.sample_count);
            const uint64_t extent=uint64_t(c.stride_bytes)*c.height;
            if(rp.color_count!=1||rp.has_depth_stencil>1||rp.render_mode!=NM_RENDER_MODE_SYSMEM||
               !rp.render_width||!rp.render_height||rp.sample_count!=1||!color_format(c.pixel_format)||
               c.layout!=NM_LAYOUT_LINEAR||c.width<rp.render_width||c.height<rp.render_height||
               c.width>MaxPixels||c.height>MaxPixels||c.stride_bytes<c.width*render_format(c.pixel_format).bytes||c.stride_bytes%64||
               c.stride_bytes>65536||extent>c.size_bytes||c.load_action>NM_LOAD_ACTION_CLEAR||
               c.store_action>NM_STORE_ACTION_STORE||!resource(c.va,extent,64,true))return deny("linear attachment");
            fb={rp.render_width,rp.render_height,c.stride_bytes,c.pixel_format};
            depth={};vertex={};
            if(rp.has_depth_stencil){
                const auto &z=rp.depth_stencil;
                if(log)std::fprintf(stderr,"Gen6 depth %ux%u pitch=%u fmt=%u layout=%u load=%u store=%u size=%llu\n",
                      z.width,z.height,z.stride_bytes,z.pixel_format,z.layout,z.load_action,z.store_action,
                      (unsigned long long)z.size_bytes);
                if((z.flags&(NM_ATT_FLAG_HAS_SEPARATE_STENCIL|NM_ATT_FLAG_HAS_STENCIL_ACTIONS))||
                   z.layout!=NM_LAYOUT_TILED_6_3||z.pixel_format!=NM_FMT_DEPTH32_FLOAT||
                   z.width<fb.width||z.height<fb.height||z.width>MaxPixels||z.height>MaxPixels||
                   z.stride_bytes<z.width*4||z.stride_bytes%256||z.stride_bytes>16384||
                   z.load_action>NM_LOAD_ACTION_CLEAR||z.store_action>NM_STORE_ACTION_STORE||
                   z.sample_count>1)return deny("depth layout");
                const uint64_t need=uint64_t(z.stride_bytes)*((z.height+15)&~15u);
                if(need>z.size_bytes||!resource(z.va,need,4096,true,NM_LAYOUT_TILED_6_3)||
                   !resource(z.va,need,4096,false,NM_LAYOUT_TILED_6_3)||
                   (z.va<c.va+extent && c.va<z.va+need))return deny("depth extent");
                depth.va=z.va;depth.pitch=z.stride_bytes;depth.layer=uint32_t(need);
                if(z.load_action==NM_LOAD_ACTION_CLEAR){
                    if(!clear_color(s,{fb.width,fb.height,z.stride_bytes,z.pixel_format},z.va,done,z.clear_value))
                        return deny("D32 clear");
                    ++clears;
                }
            }
            vertex={};rt=c.va;active=true;vs=fs=table[0]=table[1]=tableBytes[0]=tableBytes[1]=0;
            p={};constants.clear();std::memset(ubos,0,sizeof(ubos));haveViewport=false;dirty=false;
            if(c.load_action==NM_LOAD_ACTION_CLEAR){
                if(!clear_color(s,fb,rt,done,c.clear_value))return deny("clear");
                ++clears;
            }
            break;
        }
        case NM_CMD_BIND_RENDER_PIPELINE:{
            NmRenderPipelinePayload rp{};
            if(!get(rp)||a[2]||a[3]||a[4]||rp.mrt0_format!=fb.format)return deny("non-inline PSO");
            constexpr size_t offset=sizeof(rp)+sizeof(NmRenderPipelineMrtExtPayload);
            NmRenderPipelineLinkageExtPayload l{};
            if(cmd.payload_bytes<offset+sizeof(l))return deny("VPC extension");
            std::memcpy(&l,payload+offset,sizeof(l));
            if(log)std::fprintf(stderr,"Gen6 PSO regs=%u/%u blocks=%u/%u c=%u/%u coord=%x ij=%u blend=%u vary=%u stride=%u flags=%x\n",
                rp.vs_full_regs,rp.fs_full_regs,rp.vs_instrlen,rp.fs_instrlen,rp.vs_constlen_vec4s,rp.fs_constlen_vec4s,
                l.fs_fragcoord_compmask,l.fs_ij_regid[0],rp.blend_enable,rp.num_nonpos_var,rp.vpc_stride,l.flags);
            // VFD destinations are shader registers, not persistent Metal
            // buffer bindings. The frontend re-emits attributes on a bind
            // only if this PSO has vertex attributes. Never replay a prior
            // vertex layout over a new bufferless/vertex-ID shader.
            p={};vertex={};constants.clear();
            if(!set_pipeline(p,rp,l))return deny("shader or blend");
            if(!resource(rp.vs_va,128ull*p.vs_blocks,128)||!resource(rp.fs_va,128ull*p.ps_blocks,128))
                return deny("shader allocation");
            if(cmd.payload_bytes>offset+sizeof(l)){
                NmRenderPipelineExt2Payload e{};
                if(cmd.payload_bytes!=offset+sizeof(l)+sizeof(e))return deny("extended PSO size");
                std::memcpy(&e,payload+offset+sizeof(l),sizeof(e));
                if((e.ext2_flags&NM_EXT2_FLAG_HAS_PSIZE)&&rp.psize_loc==255u)
                    return deny("missing PSIZE location");
                if(e.clip_mask||e.ext2_flags&(NM_EXT2_FLAG_RASTER_DISCARD|NM_EXT2_FLAG_ALPHA_TO_ONE|
                   NM_EXT2_FLAG_ALPHA_TO_COVERAGE|NM_EXT2_FLAG_LOGIC_OP_ENABLE))return deny("extended raster state");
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
            if(a[0]>1 || !resource(a[1],std::max<uint64_t>(a[2],a[0]?64:128),64))return deny("descriptor allocation");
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
        case NM_CMD_SET_DEPTH_STENCIL_STATE:{
            NmDepthStencilPayload ds{};
            if(!get(ds)||ds.depth_compare_func>7||ds.depth_test_enable>1||ds.depth_write_enable>1)
                return deny("depth state");
            if(log)std::fprintf(stderr,"Gen6 Z enable=%u write=%u compare=%u requested_stencil=%u bound=%u\n",
                ds.depth_test_enable,ds.depth_write_enable,ds.depth_compare_func,ds.stencil_enable,unsigned(depth.va!=0));
            // Match the upstream Metal emitter: ignore default stencil state
            // if there is no stencil plane. Never touch an unbound attachment.
            ds.stencil_enable=0;
            if(!depth.va)ds.depth_test_enable=ds.depth_write_enable=0;
            depth.state=ds;
            break;
        }
        case NM_CMD_SET_VERTEX_BUFFERS:{
            if(!get(vertex)||vertex.attr_count>16||vertex.binding_count>16)return deny("VFD");
            if(log)std::fprintf(stderr,"Gen6 VFD attrs=%u bindings=%u\n",vertex.attr_count,vertex.binding_count);
            break;
        }
        case NM_CMD_SET_BLEND_COLOR:break; // no constant factors admitted
        case NM_CMD_DRAW_INDEXED_PRIMITIVES:
        case NM_CMD_DRAW_PRIMITIVES:{
            const bool indexed=cmd.opcode==NM_CMD_DRAW_INDEXED_PRIMITIVES;
            const uint32_t prim=lo(a[indexed?1:0]);
            const uint32_t first=lo(a[indexed?3:1]);
            const uint32_t count=indexed?lo(a[2]):hi(a[1]);
            const uint32_t instances=indexed?hi(a[2]):lo(a[2]);
            const uint32_t baseInstance=hi(a[indexed?3:2]);
            if(!vs||!fs||(prim!=NM_PRIM_TRIANGLE_LIST&&prim!=NM_PRIM_TRIANGLE_STRIP)||
               count<3||count>1048576||first>1048576-count||!instances||instances>4096||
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
            if(p.fetch){
                if(!resource(rt,uint64_t(fb.pitch)*fb.height,64))return deny("feedback read");
                if(dirty)flush_color(s,done);
                invalidate(s);
            }
            framebuffer(s,rt,fb,p);
            depth.bind(s);
            p.fragment_table=table[1];
            for(unsigned i=0;i<p.prefetch.count;++i){
                const auto &c=p.prefetch.cmds[i];
                const unsigned maxSlot=std::max(c.tex_bindless_id,c.samp_bindless_id);
                const uint64_t need=64ull*(1u+maxSlot);
                if(c.tex_id!=1||c.samp_id!=1||need>tableBytes[1]||
                   !resource(table[1],need,64))return deny("prefetch table");
            }
            program(s,p,vs,fs,table[0]);
            if(log)std::fprintf(stderr,"Gen6 draw=%u vfd=%u psize=%u stride=%u indexed=%d\n",
                         draws,vertex.attr_count,p.link.psize_loc,p.link.stride_in_vpc,int(indexed));
            if((vertex.attr_count||vertex.binding_count)&&!vertex_input(s,vertex,resource))return deny("VFD binding");
            if(haveViewport&&!viewport(s,fb,view))return deny("viewport");
            if(p.fetch && !feedback(s,fb,rt,done))return deny("feedback descriptor");
            emit_ubos();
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
            const auto type=prim==NM_PRIM_TRIANGLE_LIST?DI_PT_TRILIST:DI_PT_TRISTRIP;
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
            dirty=true;blends+=p.blend;tex+=p.fragment_table!=0;
            break;
        }
        case NM_CMD_END_PASS:
            if(dirty){depth.flush(s,done);flush_color(s,done);}
            s.cmd(CP_SET_VISIBILITY_OVERRIDE,{0});
            s.cmd(CP_SET_DRAW_STATE,{lo(CP_SET_DRAW_STATE__0(0,.disable_all_groups=true).value),0,0});
            active=false;dirty=false;break;
        default:return deny("opcode");
        }
    }
    if(!s.good)return NM_EMIT_ERR_OUT_OF_CAPACITY;
    if(active || !(draws||copies||clears))return deny("incomplete batch");
    storage.resize(s.n);out.words.swap(storage);
    NmIbSegmentDesc seg{};
    seg.word_count=uint32_t(s.n);seg.flags=passes?NM_IB_SEG_CONTAINS_RENDER_PASS:NM_IB_SEG_CONTAINS_BLIT;
    out.segments.push_back(seg);
    if(log)std::fprintf(stderr,"SPX Gen6 passes=%u draws=%u blended=%u fs_tables=%u copies=%u clears=%u words=%zu\n",
                        passes,draws,blends,tex,copies,clears,s.n);
    return NM_EMIT_OK;
}
} // namespace nm::pm4

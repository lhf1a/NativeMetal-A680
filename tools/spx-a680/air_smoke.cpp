// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdint>
#include <vector>
#include <fstream>
#include <iterator>
#include "air_to_nir/air_to_nir_cabi.h"
#include "cleanroom_sibling_mtlb_fixture.hpp"
#ifdef NM_SPX_EMBED_AIR
#include <mach-o/getsect.h>
#include <mach-o/ldsyms.h>
#endif

int main(int argc, char **argv) {
#ifdef NM_SPX_EMBED_AIR
 if(argc!=2 || std::strcmp(argv[1],"--air")!=0) return 64;
 constexpr uint32_t chip=NM_AIR_CHIP_ADRENO_680_1;
#else
 if (argc!=3) return 64;
 auto chip=static_cast<uint32_t>(strtoul(argv[1],nullptr,0));
#endif
 NmAirCompiler *c=nullptr;
 int rc=nm_air_compiler_create(chip,&c);
 printf("chip=%08x create=%d\n",chip,rc);fflush(stdout);
 if(rc || !c) return 2;
 if(!nm_air_compiler_has_mesa_backend(c))return 3;
 struct Ex {const char *file,*name;uint8_t stage;};
 Ex set[]={{"runtime_examples","colored_vertex",0},{"runtime_examples","colored_fragment",1},{"runtime_examples","sampled_fragment",1},{"runtime_examples","scale_and_offset",2},{"scanout_convert","scanout_convert",2},{"scanout_convert","scanout_opaque",2}};
 NmAirCompiledShader vs{};
 unsigned good=0, mask=0;
 for(const auto &x:set) {
#ifdef NM_SPX_EMBED_AIR
  unsigned long size=0;
  auto section=!std::strcmp(x.file,"runtime_examples") ? "__nm_runtime" : "__nm_scanout";
  auto ptr=getsectiondata(&_mh_execute_header,"__TEXT",section,&size);
  if(!ptr || size<32 || size>1024*1024) return 4;
  std::vector<uint8_t> bytes(ptr,ptr+size);
#else
  std::ifstream in(std::string(argv[2])+"/"+x.file+".air",std::ios::binary);
  if(!in) return 4;
  std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(in)),{});
  if(bytes.size()<32)return 5;
#endif
  auto blob=nm_test_fixture::build_synthetic_mtlb({{x.name,x.stage,bytes.data(),bytes.size(),true}});
  NmAirCompileRequest rq{};
  rq.metallib_bytes=blob.data();rq.metallib_size=blob.size();rq.function_name=x.name;
  rq.flags=NM_AIR_FLAG_BINDLESS|NM_AIR_FLAG_CAPTURE_NIR|NM_AIR_FLAG_CAPTURE_DISASM|NM_AIR_FLAG_VERIFY_MTLB_SHA;
  if(x.stage==1)rq.flags|=NM_AIR_FLAG_FS_DESC_SET_1;
  NmAirCompiledShader sh{};
  auto st=nm_air_compile(c,&rq,&sh);
  printf("name=%s stage=%u status=%d nir=%zu ir3=%zu disasm=%zu error=%.144s\n",x.name,unsigned(x.stage),int(st),sh.nir_bytes,sh.ir3_byte_count,sh.disasm_bytes,sh.error_detail_utf8?sh.error_detail_utf8:"");fflush(stdout);
  const auto &r=sh.reflection;
  if(st==NM_AIR_OK && sh.ir3_bytes && sh.ir3_byte_count && sh.disasm_bytes && sh.nir_bytes
     && r.chip_id==chip && r.stage==x.stage && r.binary_bytes==sh.ir3_byte_count) {
   uint8_t digest[32]{};
   nm::air::sha256_bytes(sh.ir3_bytes,sh.ir3_byte_count,digest);
   if(std::memcmp(digest,r.binary_sha256,sizeof(digest))!=0) return 7;
   printf("ir3_sha256 %s ",x.name);
   for(auto byte:digest) printf("%02x",unsigned(byte));
   printf("\n");
   if(chip==NM_AIR_CHIP_ADRENO_680_1 && !std::strcmp(x.name,"scale_and_offset")) {
    printf("cs blocks=%u const_vec4=%u full=%u half=%u branch=%u localid=%u wgid=%u "
           "wgsize=%u private=%u shared=%u imm=%u flags=%x uav=%u bindings=%u\n",
           r.instrlen_blocks,r.constlen_vec4s,r.full_reg_footprint,r.half_reg_footprint,
           r.branchstack,r.cs_local_id_regid,r.cs_wgid_constid,r.cs_wgsize_constid,
           r.pvtmem_size_bytes,r.shared_size_bytes,r.imm_word_count,r.flags,r.num_uavs,r.binding_count);
    for (uint32_t i=0;i<r.binding_count;i++) {
     const auto &b=r.bindings[i];
     printf("cs_binding metal=%u set=%u slot=%u kind=%u access=%u type=%u bytes=%u\n",
            b.metal_index,b.desc_set,b.desc_slot,b.kind,b.access,b.type_size,b.buffer_size);
    }
#ifdef NM_SPX_EMBED_AIR
    if(const char *path=std::getenv("NM_SPX_SCALE_OUT")) {
     // The driver accepts this single, inspected CS layout only.
     if (r.instrlen_blocks!=1 || r.constlen_vec4s!=8 || r.full_reg_footprint!=2 ||
         r.half_reg_footprint || r.branchstack || r.cs_local_id_regid ||
         r.cs_wgid_constid!=192 || r.cs_wgsize_constid!=8 || r.pvtmem_size_bytes ||
         r.shared_size_bytes || r.imm_word_count || r.flags!=0x40106 || r.num_uavs ||
         r.binding_count!=3 || !r.bindings || sh.ir3_byte_count!=256) return 8;
     for (unsigned i=0;i<3;i++) {
      const auto &b=r.bindings[i];
      if(b.metal_index!=i || b.desc_set || b.desc_slot!=i || b.kind!=(i==2?2:1) ||
         b.access!=(i==1?3:1) || b.type_size!=4 || b.buffer_size!=(i==2?4:0)) return 8;
     }
     FILE *f=std::fopen(path,"wbx");
     if(!f) return 9;
     const auto n=std::fwrite(sh.ir3_bytes,1,sh.ir3_byte_count,f);
     if(std::fclose(f) || n!=sh.ir3_byte_count) return 9;
    }
#endif
    if (std::getenv("NM_SPX_DUMP_CS") && sh.disasm_utf8)
     printf("%.*s\n",int(sh.disasm_bytes),sh.disasm_utf8);
   }
   ++good;
   mask|=1u<<x.stage;
  }
#ifdef NM_SPX_EMBED_AIR
  if(st==NM_AIR_OK && x.stage<2) {
   printf("stage=%u full=%u half=%u branch=%u flags=%x const=%u blocks=%u pvt=%u attr=%u varying=%u total=%u sys=%u pre=%u imm=%u m0=%u mask=%u vert=%u inst=%u pos=%u ij0=%u sysregs=%u\n",
          r.stage,r.full_reg_footprint,r.half_reg_footprint,r.branchstack,r.flags,r.constlen_vec4s,
          r.instrlen_blocks,r.pvtmem_size_bytes,r.attr_in,r.varying_in,r.total_in,r.sysval_in,
          r.num_sampler_prefetch,r.imm_word_count,r.fs_mrt_regid[0],r.fs_mrt_written_mask,
          r.vs_vertex_id_regid,r.vs_instance_id_regid,r.vs_pos_regid,r.fs_ij_regid[0],r.fs_sysval_regs_count);
   for(unsigned i=0;i<r.binding_count;i++) {
    const auto &b=r.bindings[i];
    printf("binding index=%u slot=%u set=%u kind=%u access=%u type=%u\n",
           b.metal_index,b.desc_slot,b.desc_set,b.kind,b.access,b.type_size);
   }
   printf("GFX coord=%u zw=%u mask=%x mrt_half=%x samp=%u inline=%u uav=%u sizes=%u/%u\n",
          r.fs_coord_xy_regid,r.fs_coord_zw_regid,r.fs_fragcoord_compmask,r.fs_mrt_half_mask,
          r.num_samp,r.inline_sampler_count,r.num_uavs,r.sizedwords,r.binary_bytes);
   if(std::getenv("NM_SPX_DUMP_GFX") && sh.disasm_utf8) printf("%.*s\n",int(sh.disasm_bytes),sh.disasm_utf8);
   if(x.stage==0){vs=sh;continue;}
   NmAirVsFsLinkage l{};
   auto link=nm_air_link_vs_fs(&vs.reflection,&sh.reflection,&l);
   printf("VPC link=%d stride=%u nonpos=%u pos=%u out=%u out0=%08x dst0=%08x interp=%08x varmask=%x\n",
          int(link),l.stride_in_vpc,l.num_nonpos_var,l.pos_loc,l.vs_out_count,l.vs_out_reg[0],
          l.vs_vpc_dst[0],l.vpc_interp_mode[0],l.varmask[0]);

   if(link!=NM_AIR_OK) return 10;
  }
#endif
  nm_air_shader_free(&sh);
 }
 nm_air_shader_free(&vs);
 nm_air_compiler_destroy(c);
 printf("AIR tests %u/%zu stage_mask=%x\n",good,sizeof(set)/sizeof(*set),mask);
 return mask==7 && good==6 ? 0 : 6;
}

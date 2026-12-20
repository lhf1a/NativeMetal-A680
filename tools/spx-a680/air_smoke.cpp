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
  nm_air_shader_free(&sh);
 }
 nm_air_compiler_destroy(c);
 printf("AIR tests %u/%zu stage_mask=%x\n",good,sizeof(set)/sizeof(*set),mask);
 return mask==7 && good==6 ? 0 : 6;
}

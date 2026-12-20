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
int main(int argc, char **argv) {
 if (argc!=3) return 64;
 auto chip=static_cast<uint32_t>(strtoul(argv[1],nullptr,0));
 NmAirCompiler *c=nullptr;
 int rc=nm_air_compiler_create(chip,&c);
 printf("chip=%08x create=%d\n",chip,rc);fflush(stdout);
 if(rc || !c) return 2;
 if(!nm_air_compiler_has_mesa_backend(c))return 3;
 struct Ex {const char *file,*name;uint8_t stage;};
 Ex set[]={{"runtime_examples","colored_vertex",0},{"runtime_examples","colored_fragment",1},{"runtime_examples","sampled_fragment",1},{"runtime_examples","scale_and_offset",2},{"scanout_convert","scanout_convert",2},{"scanout_convert","scanout_opaque",2}};
 unsigned good=0, mask=0;
 for(const auto &x:set) {
  std::ifstream in(std::string(argv[2])+"/"+x.file+".air",std::ios::binary);
  if(!in) return 4;
  std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(in)),{});
  if(bytes.size()<32)return 5;
  auto blob=nm_test_fixture::build_synthetic_mtlb({{x.name,x.stage,bytes.data(),bytes.size(),true}});
  NmAirCompileRequest rq{};
  rq.metallib_bytes=blob.data();rq.metallib_size=blob.size();rq.function_name=x.name;
  rq.flags=NM_AIR_FLAG_BINDLESS|NM_AIR_FLAG_CAPTURE_NIR|NM_AIR_FLAG_CAPTURE_DISASM|NM_AIR_FLAG_VERIFY_MTLB_SHA;
  if(x.stage==1)rq.flags|=NM_AIR_FLAG_FS_DESC_SET_1;
  NmAirCompiledShader sh{};
  auto st=nm_air_compile(c,&rq,&sh);
  printf("name=%s stage=%u status=%d nir=%zu ir3=%zu disasm=%zu error=%.144s\n",x.name,unsigned(x.stage),int(st),sh.nir_bytes,sh.ir3_byte_count,sh.disasm_bytes,sh.error_detail_utf8?sh.error_detail_utf8:"");fflush(stdout);
  if(st==NM_AIR_OK&&sh.ir3_bytes&&sh.ir3_byte_count&&sh.disasm_bytes&&sh.nir_bytes&&sh.reflection.chip_id==chip&&sh.reflection.stage==x.stage){++good;mask|=1u<<x.stage;}
  nm_air_shader_free(&sh);
 }
 nm_air_compiler_destroy(c);
 printf("AIR tests %u/%zu stage_mask=%x\n",good,sizeof(set)/sizeof(*set),mask);
 return mask==7 && good==6 ? 0 : 6;
}

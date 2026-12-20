// SPDX-License-Identifier: BSD-2-Clause-Patent
// Real installed QuartzCore AIR, explicit generic function constants.
// No cached shader bytes, no system GPU access and no exported system assets.
#include "air_to_nir/air_to_nir_cabi.h"
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <chrono>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <unistd.h>
#include <vector>
#ifdef NM_QUARTZ_CLIENT
static int spxQuartz(void *bundle,bool fp16){
    // Check all compiler entry points against this private bundle.
    Dl_info root{};
    if(!dladdr(dlsym(bundle,"nm_v2_device_create"),&root))return 17;
#define SPX_SYM(sym) auto sym=reinterpret_cast<decltype(&::sym)>(dlsym(bundle,#sym)); \
    { Dl_info info{}; if(!sym||!dladdr((const void*)sym,&info)||info.dli_fbase!=root.dli_fbase)return 18; }
    SPX_SYM(nm_air_compiler_create)
    SPX_SYM(nm_air_metallib_list_function_constants)
    SPX_SYM(nm_air_metallib_free_function_constants)
    SPX_SYM(nm_air_compile)
    SPX_SYM(nm_air_shader_free)
    SPX_SYM(nm_air_compiler_destroy)
#undef SPX_SYM
    setenv("NM_SPX_TRACE_BATCH","1",1);
    setenv("NATIVE_METAL_DISABLE_DISK_CACHE","1",1);
#else
int main(int argc,char **argv) {
    bool fp16=argc>1 && !strcmp(argv[1],"fp16");
    setbuf(stdout,nullptr);
#endif
    alarm(60);
    const char *entry="fixed_frag_lph_cpf";
    const char *path="/System/Library/Frameworks/QuartzCore.framework/Versions/A/Resources/default.metallib";
    int fd=open(path,O_RDONLY);
    struct stat s{};
    if(fd<0||fstat(fd,&s)||s.st_size<128||s.st_size>1024ll*1024*1024)return 11;
    void *data=mmap(nullptr,s.st_size,PROT_READ,MAP_PRIVATE,fd,0);
    close(fd);
    if(data==MAP_FAILED)return 12;
    NmAirCompiler *c=nullptr;
    if(nm_air_compiler_create(NM_AIR_CHIP_ADRENO_680_1,&c)!=NM_AIR_OK)return 13;
    NmAirFuncConstInfo *fcs=nullptr;uint32_t n=0;
    auto *b=static_cast<const uint8_t*>(data);
    int rc=nm_air_metallib_list_function_constants(b,s.st_size,entry,&fcs,&n);
    printf("QC entry=%s file_bytes=%llu list=%d fc=%u\n",entry,(unsigned long long)s.st_size,rc,n);
    if(rc||!n||n>1024)return 14;
    std::vector<NmAirFuncConstValue> vals(n);
    bool found=false;
    for(unsigned i=0;i<n;i++){
        vals[i].index=fcs[i].index;vals[i].type=fcs[i].type;
        if(!strcmp(fcs[i].name,"fc_generic")){
            vals[i].data[0]=1;found=true;
        }
    }
    nm_air_metallib_free_function_constants(fcs);
    if(!found)return 15;
    NmAirCompileRequest req{};
    req.metallib_bytes=b;req.metallib_size=s.st_size;
    req.function_name=entry;req.flags=NM_AIR_FLAG_BINDLESS|NM_AIR_FLAG_FS_DESC_SET_1;
    if(fp16)req.flags|=NM_AIR_FLAG_ALLOW_FP16;
    req.func_constants=vals.data();req.func_constant_count=n;
    NmAirCompiledShader sh{};
    auto begin=std::chrono::steady_clock::now();
    rc=nm_air_compile(c,&req,&sh);
    double sec=std::chrono::duration<double>(std::chrono::steady_clock::now()-begin).count();
    const auto &r=sh.reflection;
    struct rusage ru{};getrusage(RUSAGE_SELF,&ru);
    printf("QC status=%d fc_generic=1 fp16=%u elapsed=%.3fs peak_rss=%ld bytes=%zu blocks=%u regs=%u/%u pvt=%u const=%u branch=%u flags=%x uav=%u prefetch=%u data=%u samplers=%u bindings=%u err=%s\n",
      rc,(unsigned)(req.flags&NM_AIR_FLAG_ALLOW_FP16),sec,ru.ru_maxrss,sh.ir3_byte_count,r.instrlen_blocks,
      r.full_reg_footprint,r.half_reg_footprint,r.pvtmem_size_bytes,r.constlen_vec4s,r.branchstack,r.flags,
      r.num_uavs,r.num_sampler_prefetch,r.constant_data_size,r.num_samp,r.binding_count,
      sh.error_detail_utf8?sh.error_detail_utf8:"none");
    if(rc==0 && r.bindings)for(unsigned i=0;i<r.binding_count;i++){
        const auto &x=r.bindings[i];
        printf("QC kind=%u set=%u slot=%u access=%u dim=%u array=%u\n",x.kind,x.desc_set,x.desc_slot,x.access,x.tex_dim,x.tex_array);
    }
    bool ok=!rc&&sh.ir3_byte_count>=128ull*r.instrlen_blocks&&r.instrlen_blocks&&r.chip_id==NM_AIR_CHIP_ADRENO_680_1;
    nm_air_shader_free(&sh);nm_air_compiler_destroy(c);munmap(data,s.st_size);
    return ok?0:16;
}

#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Build an offscreen SQ2 NativeMetal library, NOT a system Metal bundle."""
import argparse, concurrent.futures, hashlib, os, platform, shutil, subprocess as sp, tempfile
from pathlib import Path
from audit import check

HERE=Path(__file__).resolve().parent
ROOT=HERE.parents[1]
LIBS='''freedreno/ir3/libfreedreno_ir3.a freedreno/isa/libir3encode.a
freedreno/isa/libir3decode.a freedreno/common/libfreedreno_common.a
freedreno/fdl/libfreedreno_layout.a compiler/spirv/libvtn.a
compiler/nir/libnir.a compiler/libcompiler.a compiler/isaspec/libisaspec.a
util/libmesa_util.a c11/impl/libmesa_util_c11.a util/libmesa_util_simd.a
util/blake3/libblake3.a util/libxmlconfig.a'''.split()
ABI=['HAVE_FUNC_ATTRIBUTE_PACKED=1','NDEBUG','UTIL_ARCH_LITTLE_ENDIAN=1',
     'UTIL_ARCH_BIG_ENDIAN=0','HAVE_PTHREAD=1','HAVE_TIMESPEC_GET=1','HAVE_STRUCT_TIMESPEC=1']
EXPORT=['nm_spx_a680_blit_probe','nm_air_compiler_create','nm_air_compiler_destroy',
        'nm_air_compiler_has_mesa_backend','nm_air_compile','nm_air_shader_free',
        'nm_air_compiler_revision']
TRIPLE='aarch64-apple-darwin'

def main():
    a=argparse.ArgumentParser(description=__doc__)
    a.add_argument('--mesa-src',type=Path,required=True)
    a.add_argument('--mesa-build',type=Path,required=True)
    a.add_argument('--out',type=Path,required=True)
    a.add_argument('--air-dir',type=Path,help='optional runtime_examples.air and scanout_convert.air')
    opts=a.parse_args()
    if platform.system()!='Darwin' or platform.machine()!='arm64':
        a.error('requires a native Apple Silicon build host')
    src=opts.mesa_src.resolve();b=opts.mesa_build.resolve()
    libs=[b/'src'/n for n in LIBS];out=opts.out.absolute()
    if not all(x.is_file() for x in libs):
        a.error('missing compiler-only Mesa archives: '+str([x.name for x in libs if not x.is_file()]))
    if out.exists() or out.is_symlink():
        a.error('refusing to replace an existing output')
    if shutil.disk_usage(out.parent).free<12*1024**3:
        a.error('insufficient build space')
    sdk=sp.check_output(['xcrun','--sdk','macosx','--show-sdk-path'],text=True).strip()
    air=ROOT/'cpp/air-to-nir'
    clang=['clang++','-target','arm64-apple-macos27.0','-mbranch-protection=none','-isysroot',sdk]
    cflags=['-std=c++20','-O2','-fPIC','-g0','-include',HERE/'arm64_only.h','-DNM_AIR_HAS_MESA=1',
            *['-D'+x for x in ABI],'-I',ROOT/'schema/include','-I',air/'include','-I',air/'src','-I',air/'tests']
    for base,dirs in [(src,'include src src/compiler src/compiler/nir src/compiler/spirv src/freedreno src/freedreno/common src/freedreno/ir3'),
                      (b,'src src/compiler src/compiler/nir src/compiler/spirv src/freedreno/ir3 src/freedreno/isa')]:
        for path in dirs.split():
            cflags+=['-isystem',base/path]
    with tempfile.TemporaryDirectory(prefix='sq2-build-',dir=out.parent) as tmp:
        w=Path(tmp)
        env=dict(os.environ,TMPDIR=tmp,CLANG_MODULE_CACHE_PATH=str(w/'cache'),
                 CARGO_HOME=str(w/'cargo'),CARGO_TARGET_DIR=str(w/'target'),
                 CARGO_NET_OFFLINE='true',CARGO_INCREMENTAL='0',CARGO_PROFILE_RELEASE_LTO='false',
                 CARGO_PROFILE_RELEASE_PANIC='abort',MACOSX_DEPLOYMENT_TARGET='27.0',
                 SDKROOT=sdk,RUSTFLAGS='-C target-cpu=generic')
        for key in ('CARGO_ENCODED_RUSTFLAGS','RUSTC_WRAPPER','RUSTC_WORKSPACE_WRAPPER'):
            env.pop(key,None)
        def run(args):
            sp.run(list(map(str,args)),env=env,cwd=ROOT,check=True)
        def compile_one(f):
            o=w/(f.stem+'.o')
            run([*clang,*cflags,'-c',f,'-o',o])
            return o
        def rust():
            run(['cargo','rustc','--offline','--locked','--release','-p','backend-xnu-adreno',
                 '--lib','--features','spx-a680','--target',TRIPLE,'--crate-type','staticlib'])
            return w/'target'/TRIPLE/'release/libbackend_xnu_adreno.a'
        with concurrent.futures.ThreadPoolExecutor(5) as ex:
            backend=ex.submit(rust)
            objects=list(ex.map(compile_one,sorted((air/'src').glob('*.cpp'))))
            archive=backend.result()
        for obj in objects:check(obj)
        symfile=w/'exports';symfile.write_text(''.join('_'+x+'\n' for x in EXPORT))
        image=w/'libNativeMetalA680.dylib'
        run([*clang,'-dynamiclib','-Wl,-install_name,@rpath/'+image.name,
             '-Wl,-dead_strip','-Wl,-u,_nm_spx_a680_blit_probe','-Xlinker','-exported_symbols_list','-Xlinker',symfile,
             *objects,archive,*libs,'-lz','-liconv','-framework','CoreFoundation','-framework','IOKit','-framework','Security','-o',image])
        check(image)
        syms=sp.check_output(['llvm-nm','-gU',image],text=True)
        if any('_'+s not in syms.split() for s in EXPORT):raise RuntimeError('missing API')
        deps=sp.check_output(['otool','-L',image],text=True)
        print(deps,syms)
        if any(s in deps.lower() for s in ('vulkan','turnip','libllvm','metal2vulkan')):
            raise RuntimeError('unexpected legacy runtime dependency')
        if opts.air_dir:
            # No Metal toolchain or linked private shader input is needed.
            probe=compile_one(HERE/'air_smoke.cpp')
            exe=w/'air-test'
            run([*clang,probe,air/'src/mtlb_parser.cpp','-std=c++20','-I',air/'include',
                 image,'-Wl,-rpath,@executable_path','-o',exe])
            check(exe)
            for chip in ['0x06080001','0x43050a01','0x43051401']:
                run([exe,chip,opts.air_dir.resolve()])
            denied=sp.run([exe,'0x06080000',opts.air_dir.resolve()],env=env)
            if denied.returncode!=2:raise RuntimeError('unsupported target accepted or test failed')
        print('arm64 non-PAC library:',image.stat().st_size,hashlib.sha256(image.read_bytes()).hexdigest())
        image.rename(out)

if __name__=='__main__':main()

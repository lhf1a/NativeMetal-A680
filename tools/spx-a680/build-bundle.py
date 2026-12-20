#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""NativeMetal MH_BUNDLE build, plain ARM64. A successful link is NOT a release gate."""
import concurrent.futures
import hashlib
import json
import os
from pathlib import Path
import platform
import plistlib
import shutil
import subprocess as sp
import tempfile

from audit import check
from build import ABI, LIBS, ROOT, TRIPLE, HERE

def main():
    ws = Path(os.environ['WS']).resolve()
    slot = ws/'work/stage4-gpu-fw/next'
    if slot.is_symlink() or slot.resolve()!=slot or any(slot.iterdir()):
        raise RuntimeError("the existing NFS next slot must be empty")
    if ROOT != slot.parent/'native-metal/spx' or platform.system()!='Darwin' or platform.machine()!='arm64':
        raise RuntimeError("use the NFS Mac checkout")
    if shutil.disk_usage(slot).free < 20*2**30:
        raise RuntimeError("insufficient space")
    src = ws/'unixnu-ws/.cache/mesa-work'
    mesa = ws/'unixnu-ws/build/mesa-tu-macos27-arm64'
    libs = [mesa/'src'/n for n in LIBS]
    if not all(p.is_file() for p in libs):
        raise RuntimeError("missing pinned Mesa compiler libraries")
    sdk = sp.check_output(['xcrun','--sdk','macosx','--show-sdk-path'],text=True).strip()
    pm4 = ROOT/'cpp/pm4-a740'
    shim = ROOT/'cpp/compiler-shim'
    air = ROOT/'cpp/air-to-nir'
    objc = ROOT/'objc/NativeAdrenoMetalV2'
    base = ['clang++','-target','arm64-apple-macos27.0','-mbranch-protection=none','-isysroot',sdk]
    flags = ['-std=c++20','-O2','-DNDEBUG','-g0','-fPIC','-fno-exceptions','-fno-rtti',
             '-fvisibility-inlines-hidden','-include',HERE/'arm64_only.h','-I',ROOT/'schema/include',
             '-I',pm4/'include','-I',pm4/'third_party/mesa-registers/generated',
             '-I',pm4/'third_party/mesa-registers','-I',air/'include','-I',air/'src',
             '-I',shim/'include','-I',objc]
    cflags = ['-DNM_COMPILER_HAS_MESA=1','-DNM_AIR_HAS_MESA=1',*['-D'+d for d in ABI]]
    for prefix,paths in [(src,'include src src/compiler src/compiler/nir src/compiler/spirv src/freedreno src/freedreno/common src/freedreno/ir3'),
                         (mesa,'src src/compiler src/compiler/nir src/compiler/spirv src/freedreno/ir3 src/freedreno/isa')]:
        for path in paths.split():
            cflags.extend(['-isystem',prefix/path])
    with tempfile.TemporaryDirectory(dir=slot,prefix='nm-build-') as tmp:
        w=Path(tmp)
        env=dict(os.environ,TMPDIR=tmp,COPYFILE_DISABLE='1',CLANG_MODULE_CACHE_PATH=str(w/'modules'),CARGO_HOME=str(w/'cargo'),
                 CARGO_TARGET_DIR=str(w/'target'),CARGO_NET_OFFLINE='true',CARGO_INCREMENTAL='0',
                 CARGO_PROFILE_RELEASE_LTO='false',CARGO_PROFILE_RELEASE_PANIC='abort',
                 MACOSX_DEPLOYMENT_TARGET='27.0',SDKROOT=sdk,RUSTFLAGS='-C target-cpu=generic')
        for key in ('RUSTC_WRAPPER','RUSTC_WORKSPACE_WRAPPER','CARGO_ENCODED_RUSTFLAGS'):
            env.pop(key,None)
        def run(args):
            return sp.run(list(map(str,args)),cwd=ROOT,env=env,check=True)
        def build_rust():
            run(['cargo','build','--offline','--locked','--release','--target',TRIPLE,
                 '-p','native-metal-v2-ffi','--features','backend-xnu-adreno/spx-a680'])
            return w/'target'/TRIPLE/'release/libnative_metal_v2_ffi.a'
        def compile_one(f):
            out=w/(f.name+'.o')
            extra = (['-fobjc-arc','-fno-objc-exceptions','-fno-objc-arc-exceptions',
                      '-fno-objc-msgsend-selector-stubs','-Wno-deprecated-declarations']
                    if f.suffix=='.mm' else (cflags if f.parent!=pm4/'src' else []))
            run([*base,*flags,*extra,'-c',f,'-o',out])
            return out
        sources=[objc/'NativeAdrenoMetalV2.mm']
        for source in (pm4,air,shim):
            sources.extend(sorted((source/'src').glob('*.cpp')))
        with concurrent.futures.ThreadPoolExecutor(5) as pool:
            rust=pool.submit(build_rust)
            objects=list(pool.map(compile_one,sources))
            archive=rust.result()
        bundle=w/'NativeAdrenoMetal.bundle'
        c=bundle/'Contents'
        exe=c/'MacOS/NativeAdrenoMetal'
        exe.parent.mkdir(parents=True)
        (c/'Resources').mkdir()
        run([*base,'-bundle','-Wl,-u,_nm_spx_surface_pass',*objects,archive,*libs,'-Wl,-dead_strip','-lobjc','-lz','-liconv',
             '-F',sdk+'/System/Library/PrivateFrameworks','-framework','Foundation','-framework','QuartzCore',
             '-framework','IOKit','-framework','IOSurface','-framework','IOGPU','-framework','Metal',
             '-framework','Security','-framework','CoreFoundation','-o',exe])
        ident='org.blu-sharky.NativeAdrenoMetal'
        (c/'Info.plist').write_bytes(plistlib.dumps(dict(CFBundleExecutable=exe.name, CFBundlePackageType='BNDL',
            CFBundleIdentifier=ident,CFBundleVersion='1',CFBundleShortVersionString='1',
            NSPrincipalClass='NativeAdrenoMetalDevice',LSMinimumSystemVersion='27.0')))
        run(['strip','-x',exe])
        check(exe)
        deps=sp.check_output(['otool','-L',exe],text=True,env=env)
        print(deps)
        if any(v in deps.lower() for v in ('vulkan','libllvm','turnip','@rpath','metal2vulkan')):
            raise RuntimeError('unexpected runtime dependency')
        if int.from_bytes(exe.read_bytes()[12:16],'little')!=8:
            raise RuntimeError('not MH_BUNDLE')
        symbols=sp.check_output(['llvm-nm','-g',exe],text=True,env=env)
        for symbol in ['_nm_spx_surface_pass','_OBJC_CLASS_$_NativeAdrenoMetalDevice','_OBJC_CLASS_$_IOGPUMetalDevice',
                       '_nm_v2_device_create','_nm_air_compile','_nm_pm4_a740_emit_batch_inprocess_borrowed']:
            if symbol not in symbols.split():
                raise RuntimeError('missing: '+symbol)
        (c/'Resources/gpu-build.json').write_text(json.dumps(dict(driver='NativeAdrenoMetalV2',
            arch='arm64',spx_baseline='0x17b',desktop_qualified=False),indent=2)+'\n')
        # NFS AppleDouble metadata below Contents/MacOS is otherwise
        # mistaken for unsigned nested executable code by codesign.
        for junk in bundle.rglob('._*'):
            if junk.is_symlink() or not junk.is_file() or junk.read_bytes()[:4]!=bytes.fromhex('00051607'):
                raise RuntimeError(f'unexpected sidecar: {junk}')
            junk.unlink()
        run(['codesign','--force','--sign','-','--pagesize','4096','--identifier',ident,bundle])
        run(['codesign','--verify','--strict',bundle])
        run(['codesign','-dvvv',bundle])
        check(exe)
        print('MH_BUNDLE ARM64',exe.stat().st_size,hashlib.sha256(exe.read_bytes()).hexdigest())
        print('Link audit only. No A680 render qualification. No firmware update.')
        client=w/'spx-window'
        run([*base,*flags,'-fobjc-arc','-fno-objc-exceptions','-fno-objc-msgsend-selector-stubs',
             HERE/'window.mm','-framework','AppKit','-framework','IOKit','-framework','IOSurface',
             '-framework','QuartzCore','-framework','Foundation','-o',client])
        check(client)
        run(['codesign','--verify','--strict',client])
        client.rename(slot/client.name)
        bundle.rename(slot/bundle.name)

if __name__=='__main__':
    main()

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
import sys
import tomllib

from audit import check
from build import ABI, LIBS, ROOT, TRIPLE, HERE

def stage_std_inputs(home):
    """Read only lock-selected std inputs from the host. Cargo writes under NFS."""
    rust=Path(sp.check_output(['rustc','--print','sysroot'],text=True).strip())
    locked=rust/'lib/rustlib/src/rust/library/Cargo.lock'
    name='index.crates.io-1949cf8c6b5b557f'
    reg=Path.home()/'.cargo/registry'
    def stage(rel,checksum=None):
        src=reg/rel
        if not src.is_file():
            return # cargo --offline fails if the selected target needs this crate
        data=src.read_bytes()
        if checksum and hashlib.sha256(data).hexdigest()!=checksum:
            raise RuntimeError('unexpected rust-src input: '+str(rel))
        dst=home/'registry'/rel
        dst.parent.mkdir(parents=True,exist_ok=True)
        if not dst.is_file() or dst.read_bytes()!=data:
            dst.write_bytes(data)
    index=Path('index')/name
    stage(index/'config.json')
    for pkg in tomllib.loads(locked.read_text())['package']:
        if not pkg.get('source','').startswith('registry+'):
            continue
        n=pkg['name']
        sub=(str(len(n)) if len(n)<3 else '3/'+n[0] if len(n)==3 else n[:2]+'/'+n[2:4])
        stage(index/'.cache'/sub/n)
        stage(Path('cache')/name/(n+'-'+pkg['version']+'.crate'),pkg['checksum'])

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
    base = ['clang++','-target','arm64-apple-macos27.0','-mcpu=cortex-a76','-mbranch-protection=none','-isysroot',sdk]
    flags = ['-DNM_SPX_GEN6=1','-DNM_SPX_SPARSE_RA=1','-std=c++20','-O2','-DNDEBUG','-g0','-fPIC','-fno-exceptions','-fno-rtti',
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
        # Single bounded, disposable NFS Cargo cache; no bundles or images.
        cache=w
        if os.environ.get('SPX_SESSION_CACHE')=='1':
            cache=ws/'tmp/spx-gen6-cache'
            if cache.resolve()!=cache or cache.is_symlink():
                raise RuntimeError('cache must be on the same NFS tree')
            tag=cache/'.spx-owner'
            if not cache.exists():
                cache.mkdir(mode=0o700)
                tag.write_text('spx-gen6-v1')
            if not tag.is_file() or tag.is_symlink() or tag.read_text()!='spx-gen6-v1':
                raise RuntimeError('unowned cache')
        def check_cache():
            if cache!=w:
                usage=int(sp.check_output(['du','-sk',cache],text=True).split()[0])
                if usage>1024*1024: raise RuntimeError('cache exceeds 1 GiB')
                print('Cargo cache KiB:',usage)
        check_cache()
        env=dict(os.environ,TMPDIR=tmp,COPYFILE_DISABLE='1',CLANG_MODULE_CACHE_PATH=str(w/'modules'),CARGO_HOME=str(cache/'cargo'),
                 CARGO_TARGET_DIR=str(cache/'target'),CARGO_NET_OFFLINE='true',CARGO_INCREMENTAL='0',
                 CARGO_PROFILE_RELEASE_LTO='false',CARGO_PROFILE_RELEASE_PANIC='abort',
                 MACOSX_DEPLOYMENT_TARGET='27.0',SDKROOT=sdk,RUSTFLAGS='-C target-cpu=cortex-a76')
        for key in ('RUSTC_WRAPPER','RUSTC_WORKSPACE_WRAPPER','CARGO_ENCODED_RUSTFLAGS'):
            env.pop(key,None)
        def run(args):
            return sp.run(list(map(str,args)),cwd=ROOT,env=env,check=True)
        def build_rust():
            stage_std_inputs(cache/'cargo')
            # Same plain-ARM64 std rebuild as the working §33 port: the
            # precompiled Apple Rust std includes RCpc2 atomics on this host.
            env2=dict(env,RUSTC_BOOTSTRAP='1',CARGO_PROFILE_RELEASE_CODEGEN_UNITS='8')
            sp.run(['cargo','build','-Z','build-std=std,panic_abort','--offline','--locked','--release','--target',TRIPLE,
                 '-p','native-metal-v2-ffi','--features','native-metal-v2-ffi/spx-a680'],cwd=ROOT,env=env2,check=True)
            check_cache()
            return cache/'target'/TRIPLE/'release/libnative_metal_v2_ffi.a'
        if sys.argv[1:]==['--warm-rust']:
            if cache==w: raise RuntimeError('no cache selected')
            build_rust()
            return
        if sys.argv[1:]: raise RuntimeError("unexpected build arguments")
        def compile_one(f):
            out=w/(f.name+'.o')
            extra = (['-fobjc-arc','-fno-objc-exceptions','-fno-objc-arc-exceptions',
                      '-fno-objc-msgsend-selector-stubs','-Wno-deprecated-declarations']
                    if f.suffix=='.mm' else (cflags if f.parent!=pm4/'src' else []))
            run([*base,*flags,*extra,'-c',f,'-o',out])
            return out
        sources=[objc/'NativeAdrenoMetalV2.mm', ROOT/'cpp/pm4-a680/sysmem.cpp']
        for source in (pm4,air,shim):
            sources.extend(sorted((source/'src').glob('*.cpp')))
        with concurrent.futures.ThreadPoolExecutor(5) as pool:
            rust=pool.submit(build_rust)
            objects=list(pool.map(compile_one,sources))
            archive=rust.result()
        # Override only the two RA objects before the static Mesa archive.
        from sparse_ir3 import compile_ra
        objects.extend(compile_ra(w,src,mesa,base,run))
        bundle=w/'NativeAdrenoMetal.bundle'
        c=bundle/'Contents'
        exe=c/'MacOS/NativeAdrenoMetal'
        exe.parent.mkdir(parents=True)
        (c/'Resources').mkdir()
        run([*base,'-bundle','-Wl,-u,_nm_spx_surface_pass','-Wl,-u,_nm_v2_spx_triangle',*objects,archive,*libs,'-Wl,-dead_strip','-lobjc','-lz','-liconv',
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
        for symbol in ['_nm_v2_spx_triangle','_nm_spx_surface_pass','_OBJC_CLASS_$_NativeAdrenoMetalDevice','_OBJC_CLASS_$_IOGPUMetalDevice',
                       '_nm_v2_device_create','_nm_air_compile','_nm_pm4_a740_emit_batch_inprocess_borrowed']:
            if symbol not in symbols.split():
                raise RuntimeError('missing: '+symbol)
        (c/'Resources/gpu-build.json').write_text(json.dumps(dict(driver='NativeAdrenoMetalV2',
            arch='arm64',spx_baseline='0x17b',
            desktop_qualified=(os.environ.get('SPX_DESKTOP_QUALIFIED')=='1')),indent=2)+'\n')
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
        from client import build_client
        client=build_client(w, ws, run, base, flags, air)
        client.rename(slot/client.name)
        bundle.rename(slot/bundle.name)

if __name__=='__main__':
    main()

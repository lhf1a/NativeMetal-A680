# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Run generic AIR compiler against build host's framework; not a SPX hardware test."""
import os,sys,shutil,tempfile,concurrent.futures,subprocess as sp
from pathlib import Path
from build import ROOT,HERE,ABI,LIBS
from sparse_ir3 import compile_ra
from audit import check
ws=Path(os.environ['WS'])
slot=ws/'work/stage4-gpu-fw/next'
if ROOT!=slot.parent/'native-metal/spx' or slot.resolve()!=slot or any(slot.iterdir()) or shutil.disk_usage(slot).free<20<<30:
    raise RuntimeError('requires empty next and NFS')
src=ws/'unixnu-ws/.cache/mesa-work'
mesa=ws/'unixnu-ws/build/mesa-tu-macos27-arm64'
air=ROOT/'cpp/air-to-nir'
sdk=sp.check_output(['xcrun','--sdk','macosx','--show-sdk-path'],text=True).strip()
base=['clang++','-target','arm64-apple-macos26.0','-mcpu=cortex-a76','-mbranch-protection=none','-isysroot',sdk]
flags=['-DNM_SPX_GEN6=1','-DNM_AIR_HAS_MESA=1','-DNM_SPX_SPARSE_RA=1','-std=c++20','-fno-exceptions','-fno-rtti','-O2','-g0',
       '-include',HERE/'arm64_only.h','-I',air/'include','-I',air/'src','-I',ROOT/'schema/include',*['-D'+d for d in ABI]]
for folder,dirs in [(src,'include src src/compiler src/compiler/nir src/compiler/spirv src/freedreno src/freedreno/common src/freedreno/ir3'),
                    (mesa,'src src/compiler src/compiler/nir src/compiler/spirv src/freedreno/ir3 src/freedreno/isa')]:
    for d in dirs.split():flags+=['-isystem',folder/d]
with tempfile.TemporaryDirectory(dir=slot,prefix='qc-') as tmp:
    w=Path(tmp)
    env=dict(os.environ,TMPDIR=tmp,CLANG_MODULE_CACHE_PATH=str(w/'modules'),NM_SPX_TRACE_BATCH='1',NATIVE_METAL_DISABLE_DISK_CACHE='1')
    def run(args):sp.run(args,check=True,env=env,cwd=ROOT)
    def compile_one(f):
        o=w/(f.name+'.o')
        run([*base,*flags,'-c',f,'-o',o])
        return o
    ras=compile_ra(w,src,mesa,base,run)
    with concurrent.futures.ThreadPoolExecutor(5) as pool:
        objs=list(pool.map(compile_one,[HERE/'test-quartz.cpp',*sorted((air/'src').glob('*.cpp'))]))
    exe=w/'qc'
    run([*base,'-Wl,-dead_strip',*objs,*ras,*[mesa/'src'/n for n in LIBS],'-lz','-liconv','-framework','CoreFoundation','-o',exe])
    check(exe)
    for opt in ([],['fp16']):
        p=sp.run([exe,*opt],env=env,cwd=w,timeout=65)
        print('quartz probe',opt,p.returncode)
        if p.returncode not in (0,16):sys.exit(1)
        if not opt:status=p.returncode
    sys.exit(status)

# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Link the upstream benchmark unchanged except for explicit device selection."""
from pathlib import Path
import hashlib
from audit import check
from build import HERE, ROOT

def build_client(w, ws, run, base, flags, air):
    fixture=ws/'unixnu-ws/build/adreno-metal-bridge/runtime_examples.air'
    if hashlib.sha256(fixture.read_bytes()).hexdigest()!='bbe37dc22a4d976288d72bc230c36145118fa8193d9e4f8f7a045b3e62755914':
        raise RuntimeError('unexpected runtime_examples.air input')
    source=ROOT/'tools/nm-gpubench/nm_gpubench.mm'
    code=source.read_text()
    if code.count('c.dev = MTLCreateSystemDefaultDevice();')!=1 or code.count('int main(')!=1:
        raise RuntimeError('review upstream benchmark adapter')
    print('nm-gpubench input',hashlib.sha256(source.read_bytes()).hexdigest())
    code=code.replace('c.dev = MTLCreateSystemDefaultDevice();','c.dev = selectedDevice;')
    code=code.replace('void initContext(Ctx &c)', 'static id<MTLDevice> selectedDevice;\nvoid initContext(Ctx &c)')
    code=code.replace('int main(int argc, char **argv) {',
                      'int nm_gpubench(id<MTLDevice> device, int argc, char **argv) {\n    selectedDevice=device;')
    # Unmodified all-scenarios mode. For isolated diagnosis create only
    # the PSOs touched by the selected upstream scenario. Do not edit its
    # encoder, shaders, scoring, readbacks or success criteria.
    code=code.replace('void initContext(Ctx &c) {','void initContext(Ctx &c, const Config &cfg) {').replace('initContext(ctx);','initContext(ctx,cfg);')
    groups={
        'pBlend': ['pass_fusion_plain_1k','pass_fusion_matrix','optc_boundary_sentinel','optc_rt_sentinel'],
        'pBlendDepth':['pass_fusion_matrix'],
        'pOpaque':['optc_boundary_sentinel','optc_rt_sentinel'],
        'pFetch':['fetch_blend_heavy','optc_rt_sentinel'],
        'pBlur':['blur_chain_offscreen'],
        'pOrder':['fetch_blend_order'],
    }
    for key,modes in groups.items():
        token='    c.'+key+' = makePipeline'
        if code.count(token)!=1: raise RuntimeError('upstream pipeline declarations changed')
        test=' || '.join('cfg.only[0]=="'+m+'"' for m in modes)
        code=code.replace(token,'    if (cfg.only.empty() || '+test+') c.'+key+' = makePipeline')
    bench=w/'bench.mm'
    bench.write_text(code)
    obj=w/'bench.o'
    run([*base,'-std=c++20','-fobjc-arc','-fno-objc-msgsend-selector-stubs','-O2','-c',bench,'-o',obj])
    layer=w/'layer.air'
    run(['llvm-as',HERE/'layer.ll','-o',layer])
    client=w/'spx-window'
    run([*base,*flags,'-fobjc-arc','-fno-objc-exceptions','-fno-objc-msgsend-selector-stubs',
         '-I',air/'tests',HERE/'window.mm',air/'src/mtlb_parser.cpp',obj,
         '-Xlinker','-sectcreate','-Xlinker','__TEXT','-Xlinker','__spx_air','-Xlinker',fixture,
         '-Xlinker','-sectcreate','-Xlinker','__TEXT','-Xlinker','__layer_air','-Xlinker',layer,
         '-framework','AppKit','-framework','CoreGraphics','-framework','Metal','-framework','IOKit','-framework','IOSurface',
         '-framework','QuartzCore','-framework','Foundation','-o',client])
    run(['codesign','--force','--sign','-','--pagesize','4096','--identifier','org.spx.nativebench',client])
    check(client)
    run(['codesign','--verify','--strict',client])
    return client

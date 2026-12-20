// SPDX-License-Identifier: BSD-2-Clause-Patent
// Compositor-shaped application test; does not select the system Metal device.
#include <array>
#include <chrono>
#include <cmath>
#include <vector>
extern int nm_gpubench(id<MTLDevice>, int, char **);
namespace layers {
constexpr unsigned Width=512, Height=256, Pitch=Width*4, LayerBytes=Pitch*Height;
constexpr unsigned TexW=64,TexH=32, Steps=9;
using Pixel=std::array<unsigned char,4>; // RGBA
struct Layer{unsigned x,y,w,h;Pixel color;bool texture;};
static bool pure(){
    for(uint32_t i=0;i<_dyld_image_count();i++){
        const char *p=_dyld_get_image_name(i);
        if(!p || strcasestr(p,"vulkan")||strcasestr(p,"turnip")||
           strstr(p,"/Library/GPUBundles/NativeAdrenoMetal.bundle/"))return false;
    }
    return true;
}
static Pixel texel(int x,int y,bool overlay){
    x=std::clamp(x,0,int(TexW-1));y=std::clamp(y,0,int(TexH-1));
    const bool lit=((x/5)^(y/4))&1;
    if(overlay)return lit?Pixel{238,110,46,128}:Pixel{33,179,133,96};
    return {uint8_t(20+3*x),uint8_t(20+6*y),uint8_t(lit?230:56),255};
}
static Pixel sample(unsigned x,unsigned y,bool linear,bool overlay) {
    if(!linear)return texel(x/8,y/8,overlay);
    const double u=(x+.5)/8.-.5,v=(y+.5)/8.-.5;
    int ix=int(floor(u)),iy=int(floor(v));
    Pixel q{};
    for(int i=0;i<4;i++){
        double sum=0;
        for(int j=0;j<2;j++)for(int k=0;k<2;k++)
            sum+=texel(ix+k,iy+j,overlay)[i]*(k?u-ix:1-u+ix)*(j?v-iy:1-v+iy);
        q[i]=uint8_t(std::lround(sum));
    }
    return q;
}
static Pixel over(Pixel d,Pixel s){
    Pixel q{};
    for(unsigned i=0;i<3;i++)q[i]=uint8_t((s[i]*s[3]+d[i]*(255-s[3])+127)/255);
    q[3]=d[3];
    return q;
}
static id<MTLTexture> makeSource(id<MTLDevice> dev,bool overlay) {
    auto td=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm
                            width:TexW height:TexH mipmapped:NO];
    td.storageMode=MTLStorageModeShared;td.usage=MTLTextureUsageShaderRead;
    id<MTLTexture> t=[dev newTextureWithDescriptor:td];
    if(!t)return nil;
    std::array<Pixel,TexW*TexH> data{};
    for(unsigned y=0;y<TexH;y++)for(unsigned x=0;x<TexW;x++)data[y*TexW+x]=texel(x,y,overlay);
    [t replaceRegion:MTLRegionMake2D(0,0,TexW,TexH) mipmapLevel:0 withBytes:data.data() bytesPerRow:TexW*4];
    return t;
}
static id<MTLRenderPipelineState> pipeline(id<MTLDevice> d,id<MTLLibrary> lib,bool sampled,bool blend){
    auto desc=[MTLRenderPipelineDescriptor new];
    desc.vertexFunction=[lib newFunctionWithName:@"colored_vertex"];
    desc.fragmentFunction=[lib newFunctionWithName:sampled?@"layer_fragment":@"colored_fragment"];
    if(!desc.vertexFunction||!desc.fragmentFunction){fprintf(stderr,"missing function\n");return nil;}
    auto a=desc.colorAttachments[0];a.pixelFormat=MTLPixelFormatBGRA8Unorm;a.blendingEnabled=blend;
    if(blend){
        a.sourceRGBBlendFactor=MTLBlendFactorSourceAlpha;
        a.destinationRGBBlendFactor=MTLBlendFactorOneMinusSourceAlpha;
        a.sourceAlphaBlendFactor=MTLBlendFactorZero;
        a.destinationAlphaBlendFactor=MTLBlendFactorOne;
    }
    NSError *e=nil;
    auto p=[d newRenderPipelineStateWithDescriptor:desc error:&e];
    if(!p)fprintf(stderr,"PSO sample=%d blend=%d: %s\n",int(sampled),int(blend),e.description.UTF8String);
    return p;
}
static void guardFootprint(){
    // CA can queue speculative shader compilation even after a frame
    // completes. Bound both time and memory through renderer destruction.
    alarm(60);
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY,0),^{
        for(;;){
            task_vm_info_data_t vm{};
            mach_msg_type_number_t n=TASK_VM_INFO_COUNT;
            if(task_info(mach_task_self(),TASK_VM_INFO,(task_info_t)&vm,&n)!=KERN_SUCCESS ||
               n<TASK_VM_INFO_REV1_COUNT || vm.phys_footprint>512ull*1024*1024){
                fprintf(stderr,"CA memory guard: %llu bytes\n",(unsigned long long)vm.phys_footprint);
                _exit(75);
            }
            usleep(50000);
        }
    });
}
// Exercise Apple's real layer-tree renderer in a client. This is NOT
// WindowServer and is never sufficient to authorize a desktop replacement.
static int appleLayers(id<MTLDevice> dev, IOSurfaceRef surface,bool textured){
    guardFootprint();
    auto desc=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
                           width:Width height:Height mipmapped:NO];
    desc.usage=MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
    desc.storageMode=MTLStorageModeShared;
    auto target=[dev newTextureWithDescriptor:desc iosurface:surface plane:0];
    auto q=[dev newCommandQueue];
    if(!target||!q||target.device!=dev||q.device!=dev)return 63;
    printf("CoreAnimation target=%s queue=%s device=%s\n",object_getClassName(target),object_getClassName(q),dev.name.UTF8String);
    CARenderer *renderer=[CARenderer rendererWithMTLTexture:target options:@{kCARendererMetalCommandQueue:q}];
    if(!renderer||!pure())return 65;
    const CGRect rect=CGRectMake(0,0,Width,Height);
    renderer.bounds=rect;
    [CATransaction begin];[CATransaction setDisableActions:YES];
    auto root=[CALayer layer];root.frame=rect;
    auto space=CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    const CGFloat R[]={1,0,0,1}, G[]={0,1,0,1}, B[]={0,0,1,1};
    auto red=CGColorCreate(space,R);
    auto blue=CGColorCreate(space,B);
    auto green=CGColorCreate(space,G);CGColorSpaceRelease(space);
    root.backgroundColor=red;
    auto right=[CALayer layer];right.frame=CGRectMake(256,0,256,256);
    right.backgroundColor=blue;[root addSublayer:right];
    if(textured){
        NSDictionary *cfg=@{(id)kIOSurfaceWidth:@256,(id)kIOSurfaceHeight:@256,
           (id)kIOSurfaceBytesPerRow:@1024,(id)kIOSurfaceBytesPerElement:@4,
           (id)kIOSurfaceAllocSize:@262144,(id)kIOSurfacePixelFormat:@(0x42475241)};
        auto tile=IOSurfaceCreate((__bridge CFDictionaryRef)cfg);
        if(!tile)return 70;
        if(IOSurfaceGetBytesPerRow(tile)!=1024||IOSurfaceGetAllocSize(tile)<262144||
           IOSurfaceLock(tile,0,nullptr)){CFRelease(tile);return 70;}
        auto px=(uint32_t*)IOSurfaceGetBaseAddress(tile);
        if(px)for(unsigned i=0;i<256*256;i++)
            px[i]=(i/32)&1?0xff00ffffu:0xff0000ffu;
        int err=IOSurfaceUnlock(tile,0,nullptr);
        if(!px||err){CFRelease(tile);return 70;}
        right.contents=(__bridge id)tile;
        right.magnificationFilter=kCAFilterNearest;right.minificationFilter=kCAFilterNearest;
        right.backgroundColor=nil;
        CFRelease(tile);
    }
    auto overlay=[CALayer layer];overlay.frame=CGRectMake(128,48,256,160);
    overlay.backgroundColor=green;overlay.opacity=0.5f;[root addSublayer:overlay];
    CGColorRelease(red);CGColorRelease(blue);CGColorRelease(green);
    renderer.layer=root;
    [CATransaction commit];
    for(unsigned i=0;i<8;++i) @autoreleasepool {
        const unsigned offset=32+24*i;
        [CATransaction begin];[CATransaction setDisableActions:YES];
        overlay.frame=CGRectMake(offset,48,256,160);
        [CATransaction commit];
        [renderer beginFrameAtTime:CACurrentMediaTime() timeStamp:nullptr];
        [renderer addUpdateRect:rect];[renderer render];[renderer endFrame];
        // Never issue a system-default-device draw. Wait on the provided queue.
        auto fence=[q commandBuffer];[fence commit];[fence waitUntilCompleted];
        printf("CoreAnimation sync status=%lu legacy_free=%d\n",(unsigned long)fence.status,int(pure()));
        if(IOSurfaceLock(surface,kIOSurfaceLockReadOnly,nullptr))return 66;
        const auto *ptr=(const uint8_t*)IOSurfaceGetBaseAddress(surface);
        unsigned bad=0;
        unsigned maxerr=0;
        if(ptr)for(unsigned y=0;y<Height;y++)for(unsigned x=0;x<Width;x++){
            auto pixel=ptr+y*Pitch+x*4;
            bool mixed=x>=offset&&x<offset+256&&y>=48&&y<208;
            int main=pixel[x<256?2:0],other=pixel[x<256?0:2];
            const bool cyan=textured&&x>=256&&((x/32)&1);
            const unsigned err=std::max({abs(main-(mixed?127:255)),other,
                                          abs(int(pixel[1])-(cyan?255:(mixed?128:0))),255-int(pixel[3])});
            if(err>1){
                if(bad<3)fprintf(stderr,"CA mismatch frame=%u (%u,%u) rgba=%u,%u,%u,%u mixed=%d cyan=%d\n",
                    i,x,y,pixel[2],pixel[1],pixel[0],pixel[3],int(mixed),int(cyan));
                ++bad;
            }
            maxerr=std::max(maxerr,err);
        }
        const int err=IOSurfaceUnlock(surface,kIOSurfaceLockReadOnly,nullptr);
        printf("CoreAnimation sRGB frame=%u textured=%d bad=%u/%u maxerr=%u surface=%u\n",i,int(textured),bad,Width*Height,maxerr,IOSurfaceGetID(surface));
        if(!ptr||err||bad||fence.status!=MTLCommandBufferStatusCompleted||fence.error||!pure())return 69;
    }
    renderer.layer=nil;
    [CATransaction flush];
    printf("CoreAnimation detached\n");
    return handoff(surface,false);
}

static int exercise(id<MTLDevice> dev,const char *mode,IOSurfaceRef surface) {
    const bool all=!strcmp(mode,"--layers"), multi=!strcmp(mode,"--multi-pass");
    const bool linear=!strcmp(mode,"--linear-filter"), textured=linear||all||!strcmp(mode,"--texture");
    const unsigned count=multi?4:(!textured||all?Steps:1);
    unsigned long n=0,m=0;
    auto vs=getsectiondata(&_mh_execute_header,"__TEXT","__spx_air",&n);
    auto fs=getsectiondata(&_mh_execute_header,"__TEXT","__layer_air",&m);
    if(!vs||!fs||!n||!m||n>30000||m>30000)return 51;
    auto bytes=nm_test_fixture::build_synthetic_mtlb({{"colored_vertex",0,vs,n,true},
        {"colored_fragment",1,vs,n,true},{"layer_fragment",1,fs,m,true}});
    auto data=dispatch_data_create(bytes.data(),bytes.size(),nullptr,DISPATCH_DATA_DESTRUCTOR_DEFAULT);
    NSError *error=nil;
    id<MTLLibrary> lib=[dev newLibraryWithData:data error:&error];
    if(!lib){fprintf(stderr,"layer library: %s\n",error.description.UTF8String);return 52;}
    id<MTLRenderPipelineState> first=pipeline(dev,lib,textured,multi);
    auto solid=(count>1)?pipeline(dev,lib,false,true):nil;
    auto sampleBlend=all?pipeline(dev,lib,true,true):nil;
    if(!first||(count>1&&!solid)||(all&&!sampleBlend))return 53;
    auto targetDesc=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
                                 width:Width height:Height mipmapped:NO];
    targetDesc.usage=MTLTextureUsageRenderTarget;targetDesc.storageMode=MTLStorageModeShared;
    auto target=[dev newTextureWithDescriptor:targetDesc iosurface:surface plane:0];
    if(!target||target.iosurface!=surface)return 54;
    auto t0=textured?makeSource(dev,false):nil;
    auto t1=all?makeSource(dev,true):nil;
    auto sd=[MTLSamplerDescriptor new];
    sd.minFilter=sd.magFilter=linear?MTLSamplerMinMagFilterLinear:MTLSamplerMinMagFilterNearest;
    sd.sAddressMode=sd.tAddressMode=MTLSamplerAddressModeClampToEdge;
    sd.normalizedCoordinates=YES;
    auto sampler=textured?[dev newSamplerStateWithDescriptor:sd]:nil;
    if((textured&&(!t0||!sampler))||(all&&!t1))return 55;
    auto q=[dev newCommandQueue];
    const float pos[]={-1,-1,1,-1,-1,1, -1,1,1,-1,1,1};
    auto vb=[dev newBufferWithBytes:pos length:sizeof(pos) options:MTLResourceStorageModeShared];
    if(!q||!vb)return 56;
    Layer layer[Steps]={{0,0,Width,Height,{28,43,83,uint8_t(multi?128:255)},textured}};
    id<MTLBuffer> colors[Steps]={};
    for(unsigned i=0;i<count;i++){
        if(i) layer[i]={17+i*29,9+(i*43)%136,201-i*3,94,
            {uint8_t(40+i*21),uint8_t(240-i*21),uint8_t(50+i*15),uint8_t(64+i*16)},bool(all&&i%2)};
        float v[6][4];
        for(auto &row:v)for(unsigned c=0;c<4;c++)row[c]=layer[i].color[c]/255.f;
        colors[i]=[dev newBufferWithBytes:v length:sizeof(v) options:MTLResourceStorageModeShared];
        if(!colors[i])return 57;
    }
    using Clock=std::chrono::steady_clock;
    std::vector<double> wall;
    for(int rep=0;rep<10;++rep)@autoreleasepool {
        const auto start=Clock::now();
        auto cb=[q commandBuffer];
        id<MTLRenderCommandEncoder> enc=nil;
        for(unsigned i=0;i<count;i++){
            if(i==0||multi){
                auto pass=[MTLRenderPassDescriptor renderPassDescriptor];
                auto a=pass.colorAttachments[0];
                a.texture=target;a.storeAction=MTLStoreActionStore;
                a.loadAction=multi&&!i?MTLLoadActionClear:MTLLoadActionLoad;
                a.clearColor=MTLClearColorMake(0,0,0,1);
                enc=[cb renderCommandEncoderWithDescriptor:pass];
                if(!enc)return 58;
                [enc setViewport:MTLViewport{0,0,Width,Height,0,1}];
            }
            const auto &l=layer[i];
            [enc setRenderPipelineState:i==0?first:(l.texture?sampleBlend:solid)];
            [enc setScissorRect:MTLScissorRect{l.x,l.y,l.w,l.h}];
            [enc setVertexBuffer:vb offset:0 atIndex:0];
            [enc setVertexBuffer:colors[i] offset:0 atIndex:1];
            if(l.texture){
                [enc setFragmentTexture:i?t1:t0 atIndex:0];
                [enc setFragmentSamplerState:sampler atIndex:0];
            }
            [enc drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:6];
            if(multi||i+1==count)[enc endEncoding];
        }
        [cb commit];[cb waitUntilCompleted];
        auto duration=std::chrono::duration<double,std::milli>(Clock::now()-start).count();
        if(cb.status!=MTLCommandBufferStatusCompleted||cb.error){
            fprintf(stderr,"batch status=%lu error=%s\n",(unsigned long)cb.status,cb.error.description.UTF8String);return 59;
        }
        if(rep>=2)wall.push_back(duration);
        if(rep==0 || rep==9) {
            if(IOSurfaceLock(surface,kIOSurfaceLockReadOnly,nullptr))return 60;
            const auto buf=static_cast<const uint8_t*>(IOSurfaceGetBaseAddress(surface));
            unsigned bad=0,maxerr=0;
            if(buf)for(unsigned y=0;y<Height;y++)for(unsigned x=0;x<Width;x++){
                Pixel ref{0,0,0,255};
                for(unsigned i=0;i<count;++i){
                    const auto &l=layer[i];
                    if(x<l.x||x>=l.x+l.w||y<l.y||y>=l.y+l.h)continue;
                    Pixel v=l.texture?sample(x,y,linear,i!=0):l.color;
                    ref=(!i&&!multi)?v:over(ref,v);
                }
                unsigned e=0;
                const uint8_t *g=buf+y*Pitch+4*x;
                for(unsigned c=0;c<4;c++) e=std::max(e,(unsigned)abs(int(g[c==3?3:2-c])-ref[c]));
                maxerr=std::max(e,maxerr);
                if(e>(count>1?2:linear?1:0)){
                    if(bad<2)fprintf(stderr,"mismatch x=%u y=%u actual=%u,%u,%u,%u ref=%u,%u,%u,%u\n",x,y,
                        g[2],g[1],g[0],g[3],ref[0],ref[1],ref[2],ref[3]);
                    ++bad;
                }
            }
            int unlock=IOSurfaceUnlock(surface,kIOSurfaceLockReadOnly,nullptr);
            printf("readback %s rep=%d pixels=%u bad=%u maxerr=%u\n",mode,rep,Width*Height,bad,maxerr);
            if(!buf||unlock||bad)return 61;
        }
    }
    if(!pure())return 62;
    std::sort(wall.begin(),wall.end());
    printf("SPX-BENCH %s size=%ux%u draws=%u passes=%u warmup=2 iters=8 wall_p50_ms=%.3f wall_p95_ms=%.3f legacy_images=0 surface=%u\n",
           mode,Width,Height,count,multi?count:1,wall[3],wall[7],IOSurfaceGetID(surface));
    return handoff(surface,false);
}
}
static int runLayers(io_service_t svc,const char *image,const char *mode){
    alarm(90); // bound a stalled compiler or command buffer to this test process
    setenv("NATIVE_ADRENO_METAL_FORCE_PUBLISH","1",1);
    setenv("NATIVE_METAL_DISABLE_DISK_CACHE","1",1);
    setenv("NATIVE_METAL_DISABLE_SHARED_SR_TILED","1",1);
    setenv("NATIVE_METAL_DISABLE_UBWC","1",1);
    setenv("NM_SPX_TRACE_BATCH","1",1);
    auto cls=NSClassFromString(@"NativeAdrenoMetalDevice");
    struct stat a{},b{};const char *src=cls?class_getImageName(cls):nullptr;
    if(!src||stat(src,&a)||stat(image,&b)||a.st_dev!=b.st_dev||a.st_ino!=b.st_ino)return 31;
    id<MTLDevice> d=(id<MTLDevice>)[[cls alloc] initWithAcceleratorPort:svc];
    unsetenv("NATIVE_ADRENO_METAL_FORCE_PUBLISH");
    if(!d || ![d.name containsString:@"680.1"] || !layers::pure())return 33;
    printf("renderer_pid=%d device=%s mode=%s\n",getpid(),d.name.UTF8String,mode);
    if(!strncmp(mode,"--bench",7)){
        const char *scenario=nullptr;
        if(!strcmp(mode,"--bench-plain"))scenario="pass_fusion_plain_1k";
        else if(!strcmp(mode,"--bench-blur"))scenario="blur_chain_offscreen";
        else if(!strcmp(mode,"--bench-fetch"))scenario="fetch_blend_heavy";
        else if(!strcmp(mode,"--bench-matrix"))scenario="pass_fusion_matrix";
        else if(!strcmp(mode,"--bench-boundary"))scenario="optc_boundary_sentinel";
        else if(!strcmp(mode,"--bench-rt"))scenario="optc_rt_sentinel";
        else if(!strcmp(mode,"--bench-order"))scenario="fetch_blend_order";
        else if(strcmp(mode,"--bench"))return 64;
        printf("suite=%s adapter=%s\n",scenario?scenario:"all",scenario?"device+isolated-PSOs":"device-only");
        if(!scenario){unsetenv("NM_SPX_TRACE_BATCH");alarm(180);}
        char *args[]={(char*)"nm-gpubench",(char*)"--iters",(char*)"3",(char*)"--warmup",(char*)"1",(char*)"--only",const_cast<char*>(scenario),nullptr};
        char *defaults[]={(char*)"nm-gpubench",nullptr};
        const int rc=scenario?nm_gpubench(d,7,args):nm_gpubench(d,1,defaults);
        printf("nm-gpubench exit=%d legacy_free=%d\n",rc,int(layers::pure()));
        return layers::pure()?rc:62;
    }
    using namespace layers;
    NSDictionary *cfg=@{(id)kIOSurfaceWidth:@(Width),(id)kIOSurfaceHeight:@(Height),
                        (id)kIOSurfaceBytesPerRow:@(Pitch),(id)kIOSurfaceBytesPerElement:@4,
                        (id)kIOSurfaceAllocSize:@(LayerBytes),(id)kIOSurfacePixelFormat:@(0x42475241)};
    IOSurfaceRef s=IOSurfaceCreate((__bridge CFDictionaryRef)cfg);
    if(!s||IOSurfaceGetAllocSize(s)!=LayerBytes||IOSurfaceGetBytesPerRow(s)!=Pitch)return 50;
    int rc=0;
    @autoreleasepool {
        const bool textured=!strcmp(mode,"--ca-texture");
        rc=(textured||!strcmp(mode,"--ca"))?appleLayers(d,s,textured):exercise(d,mode,s);
        printf("finished renderer rc=%d\n",rc);
    }
    printf("drained renderer pool\n");
    CFRelease(s);
    return rc;
}

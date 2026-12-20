// SPDX-License-Identifier: BSD-2-Clause-Patent
// Real Metal API test on the mounted bundle, not the system default device.
@interface NSObject (SpxMetalDiscovery)
- (id)initWithAcceleratorPort:(io_service_t)port;
@end

static int metalDraw(io_service_t svc, const char *image, bool alternate) {
    // The bundle implements a CLI-only opt-in in nm_check_publish_marker().
    // No system marker or persistent environment is changed.
    setenv("NATIVE_ADRENO_METAL_FORCE_PUBLISH","1",1);
    setenv("NATIVE_METAL_DISABLE_DISK_CACHE","1",1);
    setenv("NM_SPX_TRACE_BATCH","1",1);
    auto cls=NSClassFromString(@"NativeAdrenoMetalDevice");
    struct stat a{},b{};
    const char *src=cls?class_getImageName(cls):nullptr;
    if(!src||stat(src,&a)||stat(image,&b)||a.st_dev!=b.st_dev||a.st_ino!=b.st_ino)return 31;
    id<MTLDevice> device=(id<MTLDevice>)[[cls alloc] initWithAcceleratorPort:svc];
    unsetenv("NATIVE_ADRENO_METAL_FORCE_PUBLISH");
    if(!device){fprintf(stderr,"no Metal device from candidate\n");return 32;}
    printf("Metal name=%s registry=%llu\n",device.name.UTF8String,(unsigned long long)device.registryID);
    if(![device.name containsString:@"680.1"])return 33;
    unsigned long size=0;
    const auto ptr=getsectiondata(&_mh_execute_header,"__TEXT","__spx_air",&size);
    if(!ptr||!size||size>30000)return 34;
    auto bytes=nm_test_fixture::build_synthetic_mtlb({
        {"colored_vertex",0,ptr,size,true},{"colored_fragment",1,ptr,size,true}});
    auto data=dispatch_data_create(bytes.data(),bytes.size(),nullptr,DISPATCH_DATA_DESTRUCTOR_DEFAULT);
    NSError *error=nil;
    id<MTLLibrary> lib=[device newLibraryWithData:data error:&error];
    if(!lib){fprintf(stderr,"library: %s\n",error.description.UTF8String);return 35;}
    MTLRenderPipelineDescriptor *desc=[[MTLRenderPipelineDescriptor alloc] init];
    desc.vertexFunction=[lib newFunctionWithName:@"colored_vertex"];
    desc.fragmentFunction=[lib newFunctionWithName:@"colored_fragment"];
    desc.colorAttachments[0].pixelFormat=MTLPixelFormatBGRA8Unorm;
    if(!desc.vertexFunction||!desc.fragmentFunction)return 36;
    id<MTLRenderPipelineState> pipeline=[device newRenderPipelineStateWithDescriptor:desc error:&error];
    if(!pipeline){fprintf(stderr,"PSO error: %s\n",error.description.UTF8String);return 37;}
    printf("MTLRenderPipelineState=%s vs=%s fs=%s\n",object_getClassName(pipeline),
           desc.vertexFunction.name.UTF8String,desc.fragmentFunction.name.UTF8String);
    MTLRenderPipelineDescriptor *invalid=[desc copy];
    invalid.colorAttachments[0].blendingEnabled=YES;
    invalid.colorAttachments[0].sourceRGBBlendFactor=MTLBlendFactorBlendColor;
    if([device newRenderPipelineStateWithDescriptor:invalid error:&error])return 38;
    printf("unsupported constant blend rejected\n");
    NSDictionary *cfg=@{(id)kIOSurfaceWidth:@(W),(id)kIOSurfaceHeight:@(H),
        (id)kIOSurfaceBytesPerRow:@(Stride),(id)kIOSurfaceBytesPerElement:@4,
        (id)kIOSurfaceAllocSize:@(Bytes),(id)kIOSurfacePixelFormat:@(0x42475241)};
    IOSurfaceRef s=IOSurfaceCreate((__bridge CFDictionaryRef)cfg);
    if(!s || IOSurfaceGetAllocSize(s)!=Bytes || IOSurfaceGetBytesPerRow(s)!=Stride)return 39;
    auto release=[&](int rc){CFRelease(s);return rc;};
    if(IOSurfaceLock(s,0,nullptr))return release(40);
    auto dst=static_cast<uint32_t*>(IOSurfaceGetBaseAddress(s));
    if(dst)std::fill_n(dst,W*H,0xff211812u);
    if(IOSurfaceUnlock(s,0,nullptr)||!dst)return release(41);
    auto td=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
                            width:W height:H mipmapped:NO];
    td.usage=MTLTextureUsageRenderTarget;
    td.storageMode=MTLStorageModeShared;
    id<MTLTexture> target=[device newTextureWithDescriptor:td iosurface:s plane:0];
    if(!target || target.iosurface!=s)return release(42);
    const float r=alternate?.5f:.75f;
    float vertices[]={-r,-r,r,-r,0.f,r};
    float color[]={0.f,1.f,0.f,1.f,0.f,1.f,0.f,1.f,0.f,1.f,0.f,1.f};
    if(alternate)for(unsigned i=0;i<3;i++){color[4*i]=1.f;color[4*i+1]=0.f;}
    auto vb=[device newBufferWithBytes:vertices length:sizeof(vertices) options:MTLResourceStorageModeShared];
    auto cb=[device newBufferWithBytes:color length:sizeof(color) options:MTLResourceStorageModeShared];
    auto queue=[device newCommandQueue];
    auto commands=[queue commandBuffer];
    MTLRenderPassDescriptor *rp=[MTLRenderPassDescriptor renderPassDescriptor];
    rp.colorAttachments[0].texture=target;
    rp.colorAttachments[0].loadAction=MTLLoadActionLoad;
    rp.colorAttachments[0].storeAction=MTLStoreActionStore;
    id<MTLRenderCommandEncoder> enc=[commands renderCommandEncoderWithDescriptor:rp];
    if(!vb || !cb || !commands || !enc)return release(43);
    [enc setRenderPipelineState:pipeline];
    [enc setViewport:MTLViewport{0,0,W,H,0,1}];
    [enc setScissorRect:MTLScissorRect{0,0,W,H}];
    [enc setVertexBuffer:vb offset:0 atIndex:0];
    [enc setVertexBuffer:cb offset:0 atIndex:1];
    [enc drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
    [enc endEncoding];
    [commands commit];
    [commands waitUntilCompleted];
    printf("Metal command status=%lu error=%s\n",(unsigned long)commands.status,
           commands.error ? commands.error.description.UTF8String : "none");
    if(commands.status!=MTLCommandBufferStatusCompleted || commands.error)return release(44);
    if(IOSurfaceLock(s,kIOSurfaceLockReadOnly,nullptr))return release(45);
    dst=static_cast<uint32_t*>(IOSurfaceGetBaseAddress(s));
    unsigned ink=0,bad=0;
    if(dst)for(int y=0;y<int(H);y++)for(int x=0;x<int(W);x++){
        const auto c=dst[y*W+x];
        const int top=alternate?32:16;
        const int bottom=int(H)-top;
        const int d=(2*y+1-2*top)-abs(2*x+1-int(W));
        const bool inked=c==(alternate?0xffff0000u:0xff00ff00u);
        const bool outside=(y>=bottom || d<0);
        const bool inside=(y<bottom && d>0);
        ink+=inked;
        if((inside&&!inked)||(outside&&inked)||(!inked&&c!=0xff211812)){
            if(bad<3)fprintf(stderr,"Metal mismatch %d,%d 0x%08x\n",x,y,c);
            bad++;
        }
    }
    int rc=IOSurfaceUnlock(s,kIOSurfaceLockReadOnly,nullptr);
    printf("MTL variant=%s ",alternate?"red-small":"green-large");
    printf("MTL triangle pixels=%zu ink=%u bad=%u IOSurfaceID=%u\n",W*H,ink,bad,IOSurfaceGetID(s));
    if(rc || !dst || bad || !ink)return release(46);
    // Only the separate display child talks to the installed compositor.
    for (uint32_t i=0;i<_dyld_image_count();++i){
        const char *path=_dyld_get_image_name(i);
        if(!path) return release(47);
        // System Metal.framework can load Apple's flatbuffers codec. It is
        // not libLLVM.dylib. Log this exact codec separately, without exempting
        // other libraries or changing the plugin dependency audit.
        constexpr char prefix[]="/System/Library/PrivateFrameworks/GPUCompiler.framework/Versions/";
        if(!strncmp(path,prefix,sizeof(prefix)-1) && strrchr(path,'/') &&
           !strcmp(strrchr(path,'/'),"/libllvm-flatbuffers.dylib")){
            printf("system_codec=%s\n",path);
            continue;
        }
        if(strcasestr(path,"vulkan") || strcasestr(path,"turnip") ||
           strcasestr(path,"libLLVM") || strstr(path,"/Library/GPUBundles/NativeAdrenoMetal.bundle/")){
            fprintf(stderr,"foreign renderer in Metal test process: %s\n",path);
            return release(47);
        }
    }
    printf("renderer_pid=%d legacy_images=0\n",getpid());
    return release(handoff(s,false));
}

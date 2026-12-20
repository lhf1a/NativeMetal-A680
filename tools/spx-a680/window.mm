// SPDX-License-Identifier: BSD-2-Clause-Patent
// Exercise the signed candidate in an isolated process. No plugin installation,
// no MTLCreateSystemDefaultDevice and no DPU/scanout or foreign window access.
#import <AppKit/AppKit.h>
#import <Metal/Metal.h>
#import <objc/runtime.h>
#include <algorithm>
#import <QuartzCore/QuartzCore.h>
#import <QuartzCore/CARenderer.h>
#import <IOSurface/IOSurface.h>
#import <IOKit/IOKitLib.h>
#include <dlfcn.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
#include <initializer_list>
#include <mach-o/getsect.h>
#include <mach-o/dyld.h>
#include <mach-o/ldsyms.h>
#include "NativeMetalV2FFI.h"
#include "cleanroom_sibling_mtlb_fixture.hpp"
#include <mach/mach.h>
#include <spawn.h>
#include <sys/wait.h>
#include <errno.h>
extern char **environ;
static char *selfPath;

using SurfacePass = uint64_t (*)(io_service_t, void *, size_t, uint32_t);
using OpenDevice = decltype(&nm_v2_device_create);
using Triangle = int32_t (*)(NmV2Device*, void*, size_t, const void*, size_t, uint64_t*);
using CloseDevice = decltype(&nm_v2_device_destroy);
constexpr size_t W=256,H=128,Stride=W*4,Bytes=Stride*H;

static io_service_t accelerator() {
    io_service_t s=IOServiceGetMatchingService(kIOMainPortDefault,IOServiceMatching("AGXAccelerator"));
    if (!s) return 0;
    io_registry_entry_t parent=0;
    bool valid=IORegistryEntryGetParentEntry(s,kIOServicePlane,&parent)==0 && parent &&
        IOObjectConformsTo(parent,"NativeAdrenoGpuPublished");
    if(parent) IOObjectRelease(parent);
    if(valid) return s;
    IOObjectRelease(s);
    return 0;
}

static int show(IOSurfaceRef surface, bool compressed) {
    [NSApplication sharedApplication];
    [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];
    [NSApp finishLaunching];
    NSWindow *win=[[NSWindow alloc] initWithContentRect:NSMakeRect(150,150,IOSurfaceGetWidth(surface),IOSurfaceGetHeight(surface))
              styleMask:NSWindowStyleMaskBorderless backing:NSBackingStoreBuffered defer:NO];
    win.releasedWhenClosed=NO;
    win.ignoresMouseEvents=YES;
    win.hasShadow=YES;
    win.level=NSFloatingWindowLevel;
    NSView *view=win.contentView;
    view.wantsLayer=YES;
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    view.layer.contents=(__bridge id)surface;
    view.layer.contentsGravity=kCAGravityResize;
    view.layer.magnificationFilter=kCAFilterNearest;
    [CATransaction commit];
    [win orderFrontRegardless];
    unsigned visible=0, ordered=0;
    for(unsigned i=0;i<24;i++) {
        [win setFrameOrigin:NSMakePoint(150+2*i,150)];
        [win displayIfNeeded];
        [CATransaction flush];
        NSDate *until=[NSDate dateWithTimeIntervalSinceNow:0.055];
        while(until.timeIntervalSinceNow>0) {
            NSEvent *event=[NSApp nextEventMatchingMask:NSEventMaskAny untilDate:until
                                  inMode:NSDefaultRunLoopMode dequeue:YES];
            if(!event) break;
            [NSApp sendEvent:event];
        }
        if(win.isVisible) ordered++;
        if(win.isVisible && (win.occlusionState & NSWindowOcclusionStateVisible)) visible++;
    }
    printf("ordered=%u/24 child_pid=%d ",ordered,getpid());
    printf("client_window=%ld visible_samples=%u/24 IOSurfaceID=%u source=%s\n",
           (long)win.windowNumber,visible,IOSurfaceGetID(surface),compressed?"ubwc3-resolve":"linear");
    [win orderOut:nil];
    view.layer.contents=nil;
    [CATransaction flush];
    [win close];
    return visible?0:12;
}

// Keep AppKit and the candidate in different processes. Only one send
// right to this new IOSurface is inherited; no global lookup or pixel copy.
static int handoff(IOSurfaceRef s,bool ubwc) {
    mach_port_array_t old=nullptr;
    mach_msg_type_number_t n=0;
    if(mach_ports_lookup(mach_task_self(),&old,&n)!=KERN_SUCCESS) return 15;
    if(n>3) return 15;
    mach_port_t slot[3]={};
    for(unsigned i=0;i<n;i++)slot[i]=old[i];
    if(slot[2]!=MACH_PORT_NULL){ fprintf(stderr,"reserved slot busy\n"); return 16; }
    slot[2]=IOSurfaceCreateMachPort(s);
    if(!slot[2] || mach_ports_register(mach_task_self(),slot,3)!=KERN_SUCCESS) return 17;
    char idstr[24];
    snprintf(idstr,sizeof(idstr),"%u",IOSurfaceGetID(s));
    char *args[]={selfPath,(char*)"--display",idstr,(char*)(ubwc?"ubwc":"linear"),nullptr};
    pid_t child=0;
    const int r=posix_spawn(&child,selfPath,nullptr,nullptr,args,environ);
    const kern_return_t restored=mach_ports_register(mach_task_self(),old,n);
    for(unsigned i=0;i<n;i++) if(old[i]) mach_port_deallocate(mach_task_self(),old[i]);
    if(n) vm_deallocate(mach_task_self(),(vm_address_t)old,n*sizeof(mach_port_t));
    mach_port_deallocate(mach_task_self(),slot[2]);
    if(r) return 18;
    int status=0;
    while(waitpid(child,&status,0)<0) if(errno!=EINTR) return 19;
    return (restored==KERN_SUCCESS && WIFEXITED(status)) ? WEXITSTATUS(status):20;
}

static int displayChild(const char *idstr, bool ubwc) {
    mach_port_array_t ports=nullptr;
    mach_msg_type_number_t n=0;
    if(mach_ports_lookup(mach_task_self(),&ports,&n)!=KERN_SUCCESS || n!=3 || !ports[2])return 21;
    IOSurfaceRef surface=IOSurfaceLookupFromMachPort(ports[2]);
    for(unsigned i=0;i<n;i++)if(ports[i])mach_port_deallocate(mach_task_self(),ports[i]);
    vm_deallocate(mach_task_self(),(vm_address_t)ports,n*sizeof(mach_port_t));
    if(!surface || IOSurfaceGetID(surface)!=strtoul(idstr,nullptr,10) ||
       !((IOSurfaceGetWidth(surface)==W && IOSurfaceGetHeight(surface)==H) ||
         (IOSurfaceGetWidth(surface)==512 && IOSurfaceGetHeight(surface)==256))) return 22;
    int rc=show(surface,ubwc);
    CFRelease(surface);
    return rc;
}

static int render(io_service_t svc, SurfacePass pass, bool compressed,
                  Triangle tri=nullptr, OpenDevice open=nullptr, CloseDevice close=nullptr) {
    NSDictionary *config=@{(id)kIOSurfaceWidth:@(W),(id)kIOSurfaceHeight:@(H),
        (id)kIOSurfaceBytesPerRow:@(Stride),(id)kIOSurfaceBytesPerElement:@4,
        (id)kIOSurfaceAllocSize:@(Bytes),(id)kIOSurfacePixelFormat:@(0x42475241)};
    IOSurfaceRef s=IOSurfaceCreate((__bridge CFDictionaryRef)config);
    if(!s) return 5;
    int rc=6;
    if(IOSurfaceGetWidth(s)==W && IOSurfaceGetHeight(s)==H && IOSurfaceGetBytesPerRow(s)==Stride &&
       IOSurfaceGetBytesPerElement(s)==4 && IOSurfaceGetPixelFormat(s)==0x42475241 &&
       IOSurfaceGetAllocSize(s)==Bytes && IOSurfaceGetPlaneCount(s)==0 && !IOSurfaceLock(s,0,nullptr)){
        void *p=IOSurfaceGetBaseAddress(s);
        uint64_t fence=0;
        if (p && !((uintptr_t)p&4095)) {
            memset(p,0xa5,Bytes);
            if(!tri) {
                fence=pass(svc,p,Bytes,compressed);
            } else {
                unsigned long size=0;
                auto air=getsectiondata(&_mh_execute_header,"__TEXT","__spx_air",&size);
                NmV2Device *dev=nullptr;
                if(air && size && size<=30000 && open(svc,&dev)==0 && dev){
                    const auto blob=nm_test_fixture::build_synthetic_mtlb({
                        {"colored_vertex",0,air,size,true},{"colored_fragment",1,air,size,true}});
                    uint64_t f[2]={};
                    auto status=tri(dev,p,Bytes,blob.data(),blob.size(),f);
                    printf("nm_v2_spx_triangle=%d draw=%llu copy=%llu\n",status,
                           (unsigned long long)f[0],(unsigned long long)f[1]);
                    if(!status && f[0] && f[1]>f[0])fence=f[1];
                    close(dev);
                }
            }
        }
        int unlock=IOSurfaceUnlock(s,0,nullptr);
        printf("mode=%s fence=%llu surface_bytes=%zu unlock=%d\n",
               tri?"sysmem-vs-fs":(compressed?"UBWC3":"linear"),(unsigned long long)fence,Bytes,unlock);
        rc=7;
        if(fence && !unlock && !IOSurfaceLock(s,kIOSurfaceLockReadOnly,nullptr)){
            static constexpr uint32_t colors[]={0xff1a2642,0xff20c78d,0xffffbc30,0xffea4c58};
            auto data=(const uint32_t*)IOSurfaceGetBaseAddress(s);
            size_t matches=0;
            if(data) for(size_t i=0;i<W*H;i++){
                if(!tri){matches+=data[i]==colors[(i%W)/64];continue;}
                int x=int(i%W),y=int(i/W);
                int left=143-y,right=112+y;
                bool shouldPaint=y>=16 && y<112 && x>=left && x<right;
                bool canPaint=y>=16 && y<112 && x>=left && x<=right;
                if(x==left && y>=16 && y<112)shouldPaint=false;
                matches+=(canPaint && data[i]==0xff00ff00) || (!shouldPaint && data[i]==0xff211812);
            }
            printf("relocked_match=%zu/%zu seed=%u\n",matches,W*H,IOSurfaceGetSeed(s));
            int result=IOSurfaceUnlock(s,kIOSurfaceLockReadOnly,nullptr);
            printf("renderer_pid=%d IOSurfaceID=%u\n",getpid(),IOSurfaceGetID(s));
            rc=(matches==W*H && !result)?handoff(s,compressed):8;
        }
    }
    CFRelease(s);
    return rc;
}

#include "metal-draw.inc"
#include "layer-test.inc"
#define NM_QUARTZ_CLIENT 1
#include "test-quartz.cpp"

int main(int argc,char **argv){
    @autoreleasepool {
        setvbuf(stdout,nullptr,_IONBF,0);
        if(geteuid()==0) return 64;
        selfPath=argv[0];
        if(argc==4 && !strcmp(argv[1],"--display")) return displayChild(argv[2],!strcmp(argv[3],"ubwc"));
        if(argc!=3) return 64;
        NSString *path=[NSString stringWithUTF8String:argv[1]];
        NSBundle *bundle=[NSBundle bundleWithPath:path];
        if(!bundle || ![bundle.bundleIdentifier isEqual:@"org.blu-sharky.NativeAdrenoMetal"]) return 65;
        for(uint32_t i=0;i<_dyld_image_count();++i){
            const auto img=_dyld_get_image_name(i);
            if(img && strcasestr(img,"libllvm"))printf("preload=%s\n",img);
        }
        void *h=dlopen(bundle.executablePath.fileSystemRepresentation,RTLD_NOW|RTLD_LOCAL);
        if(!h){ fprintf(stderr,"bundle: %s\n",dlerror()); return 66; }
        auto pass=(SurfacePass)dlsym(h,"nm_spx_surface_pass");
        auto open=(OpenDevice)dlsym(h,"nm_v2_device_create");
        auto close=(CloseDevice)dlsym(h,"nm_v2_device_destroy");
        auto tri=(Triangle)dlsym(h,"nm_v2_spx_triangle");
        auto info=(decltype(&nm_v2_device_get_info))dlsym(h,"nm_v2_device_get_info");
        if(!tri || !info) return 69;
        Dl_info source{};
        if(!pass||!open||!close){
            fprintf(stderr,"symbols pass:%d open:%d close:%d error:%s\n",!!pass,!!open,!!close,dlerror());
            return 67;
        }
        const char *want=bundle.executablePath.fileSystemRepresentation;
        struct stat actual{}, expected{};
        for (auto fn : {(const void*)pass,(const void*)open,(const void*)close,(const void*)tri,(const void*)info}) {
            if(!dladdr(fn,&source) || !source.dli_fname) {fprintf(stderr,"dladdr failed\n"); return 67;}
            fprintf(stderr,"source=%s expected=%s\n",source.dli_fname,want);
            // APFS union paths may differ. Require the same vnode, not a substring.
            if(stat(want,&expected)||stat(source.dli_fname,&actual) ||
               expected.st_dev!=actual.st_dev || expected.st_ino!=actual.st_ino) return 67;
        }
        printf("loaded=%s principal=%s uid=%u\n",source.dli_fname,
               [[bundle objectForInfoDictionaryKey:@"NSPrincipalClass"] UTF8String],geteuid());
        io_service_t svc=accelerator();
        if(!svc) return 68;
        int rc=64;
        if(!strcmp(argv[2],"--quartz")||!strcmp(argv[2],"--quartz-half")){
            layers::guardFootprint();
            rc=spxQuartz(h,!strcmp(argv[2],"--quartz-half"));
        }else if(!strcmp(argv[2],"--device")){
            NmV2Device *device=nullptr;
            const int32_t result=open(svc,&device);
            printf("nm_v2_device_create=%d device=%s\n",result,device?"present":"null");
            NmV2DeviceInfo d{};
            rc=(!result && device && !info(device,&d) && d.chip_id==0x06080001 &&
                d.va_start==(1ull<<32) && d.va_size==(1ull<<32) && d.gmem_bytes==(2u<<20)
                && d.owned_coherent && d.address_space_generation)?0:78;
            printf("device chip=%08x gen=%llu gmem=%u coherent=%u va=%llx+%llx\n",
                   d.chip_id,(unsigned long long)d.address_space_generation,d.gmem_bytes,
                   d.owned_coherent,(unsigned long long)d.va_start,(unsigned long long)d.va_size);
            if(device) close(device);
        }else if(!strcmp(argv[2],"--metal")||!strcmp(argv[2],"--metal-alt")){
            rc=metalDraw(svc,want,!strcmp(argv[2],"--metal-alt"));
        }else if(!strncmp(argv[2],"--bench",7)||!strcmp(argv[2],"--blend")||
                 !strcmp(argv[2],"--texture")||!strcmp(argv[2],"--layers")||!strcmp(argv[2],"--ca")||
                 !strcmp(argv[2],"--ca-texture")||
                 !strcmp(argv[2],"--linear-filter")||!strcmp(argv[2],"--multi-pass")){
            rc=runLayers(svc,want,argv[2]);
        }else if(!strcmp(argv[2],"--triangle")){
            rc=render(svc,pass,false,tri,open,close);
        }else if(!strcmp(argv[2],"--linear")||!strcmp(argv[2],"--ubwc")){
            rc=render(svc,pass,!strcmp(argv[2],"--ubwc"));
        }
        IOObjectRelease(svc);
        return rc;
    }
}

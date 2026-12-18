// hostinfo: what a process can learn about its host (process info, sysctl, screens), "key value" per line, so a Mac's
// and juicebox's can be diffed. Public API only.
#import <Foundation/Foundation.h>
#import <AppKit/AppKit.h>
#import <Metal/Metal.h>
#include <sys/sysctl.h>
static void sys(const char *name) {
    char buf[256] = {0}; size_t len = sizeof buf;
    if (sysctlbyname(name, buf, &len, NULL, 0) != 0) { printf("sysctl.%s (error)\n", name); return; }
    if (len == 4) printf("sysctl.%s %d\n", name, *(int *)buf);
    else if (len == 8) printf("sysctl.%s %lld\n", name, *(long long *)buf);
    else printf("sysctl.%s %.*s\n", name, (int)len, buf);
}
int main(void) {
    @autoreleasepool {
        NSProcessInfo *p = NSProcessInfo.processInfo;
        printf("physicalMemory %llu\n", p.physicalMemory);
        printf("processorCount %lu\n", (unsigned long)p.processorCount);
        printf("activeProcessorCount %lu\n", (unsigned long)p.activeProcessorCount);
        printf("thermalState %ld\n", (long)p.thermalState);
        printf("lowPowerMode %d\n", p.lowPowerModeEnabled);
        printf("os %s\n", p.operatingSystemVersionString.UTF8String);
        const char *names[] = {"hw.memsize", "hw.ncpu", "hw.physicalcpu", "hw.logicalcpu", "hw.model", "hw.machine",
                 "machdep.cpu.brand_string", "hw.cpufamily", "hw.optional.arm64", "kern.osversion", "kern.osproductversion",
                 "hw.pagesize", "hw.perflevel0.physicalcpu", "hw.perflevel1.physicalcpu", "hw.nperflevels", "kern.hv_vmm_present",
                 "hw.cachelinesize", "hw.l2cachesize", "hw.memsize_usable", "hw.cpusubtype", "hw.optional.arm.FEAT_FP16"};
        for (unsigned i = 0; i < sizeof names / sizeof *names; i++) sys(names[i]);
        id<MTLDevice> d = MTLCreateSystemDefaultDevice();
        printf("recommendedMaxWorkingSetSize %llu\n", d.recommendedMaxWorkingSetSize);
        printf("currentAllocatedSize>0 %d\n", d.currentAllocatedSize > 0);
        printf("maxBufferLength %lu\n", (unsigned long)d.maxBufferLength);
        printf("screens %lu\n", (unsigned long)NSScreen.screens.count);
        for (NSScreen *s in NSScreen.screens) {
            printf("screen %s scale %g frame %gx%g depth %d\n", s.localizedName.UTF8String, s.backingScaleFactor, s.frame.size.width, s.frame.size.height, (int)s.depth);
        }
    }
    return 0;
}

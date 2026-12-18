// passcapture: interposed (DYLD_INSERT_LIBRARIES) into the process that renders (actool's AssetCatalogAgent-AssetRuntime):
// logs Metal device and queue creation and copies each Metal 3 render pass's single-sample 2D color attachments (at
// least $PASSDUMP_MIN wide) after the pass, written to $PASSDUMP_DIR when the command buffer completes. Build without ARC
// (-fno-objc-arc). Public Metal API only.
#import <Metal/Metal.h>
#import <objc/runtime.h>
#include <unistd.h>
static void logLine(const char *s) {
    char p[512]; snprintf(p, sizeof p, "%s/probe-%d", getenv("PASSDUMP_DIR"), getpid());
    FILE *f = fopen(p, "a"); if (f) { fprintf(f, "%s\n", s); fclose(f); }
}
static void hookDevice(id d);
static id<MTLDevice> my_create(void) NS_RETURNS_RETAINED;
static id<MTLDevice> my_create(void) { logLine("MTLCreateSystemDefaultDevice"); id<MTLDevice> d = MTLCreateSystemDefaultDevice(); hookDevice(d); return d; }
static NSArray *my_copyall(void) NS_RETURNS_RETAINED;
static NSArray *my_copyall(void) { logLine("MTLCopyAllDevices"); NSArray *a = MTLCopyAllDevices(); for (id d in a) hookDevice(d); return a; }
__attribute__((used)) static struct { const void *n, *o; } interposers[] __attribute__((section("__DATA,__interpose"))) = {
    { (const void *)my_create, (const void *)MTLCreateSystemDefaultDevice },
    { (const void *)my_copyall, (const void *)MTLCopyAllDevices },
};
static IMP o1, o2, o3;
static IMP ocb1, ocb2, ocb3, orced;
static IMP oend, ocommit;
static char kCB, kDesc, kIndex, kList, kPasses;
static int cbCounter;
static void endEnc(id self, SEL _cmd);
static void commitCB(id self, SEL _cmd);
static id rced(id s, SEL c, MTLRenderPassDescriptor *d) {
    id enc = ((id (*)(id, SEL, id))orced)(s, c, d);
    if (!enc) return enc;
    if (!oend) {
        Method m = class_getInstanceMethod(object_getClass(enc), @selector(endEncoding));
        oend = method_getImplementation(m); method_setImplementation(m, (IMP)endEnc);
    }
    objc_setAssociatedObject(enc, &kCB, s, OBJC_ASSOCIATION_ASSIGN);
    objc_setAssociatedObject(enc, &kDesc, [[d copy] autorelease], OBJC_ASSOCIATION_RETAIN);
    NSNumber *n = objc_getAssociatedObject(s, &kPasses);
    int p = n ? n.intValue : 0;
    objc_setAssociatedObject(s, &kPasses, @(p + 1), OBJC_ASSOCIATION_RETAIN);
    objc_setAssociatedObject(enc, &kIndex, @(p), OBJC_ASSOCIATION_RETAIN);
    return enc;
}
static void endEnc(id self, SEL _cmd) {
    ((void (*)(id, SEL))oend)(self, _cmd);
    id<MTLCommandBuffer> cb = objc_getAssociatedObject(self, &kCB);
    MTLRenderPassDescriptor *d = objc_getAssociatedObject(self, &kDesc);
    int pass = [objc_getAssociatedObject(self, &kIndex) intValue];
    if (!cb || !d) return;
    int minw = getenv("PASSDUMP_MIN") ? atoi(getenv("PASSDUMP_MIN")) : 256;
    NSMutableArray *list = objc_getAssociatedObject(cb, &kList);
    if (!list) { list = [NSMutableArray array]; objc_setAssociatedObject(cb, &kList, list, OBJC_ASSOCIATION_RETAIN); }
    id<MTLBlitCommandEncoder> blit = nil;
    for (int a = 0; a < 8; a++) {
        id<MTLTexture> t = d.colorAttachments[a].texture;
        if (!t || t.sampleCount > 1 || t.width < (NSUInteger)minw || t.storageMode == MTLStorageModeMemoryless || t.textureType != MTLTextureType2D) continue;
        NSUInteger bpp = 0;
        switch (t.pixelFormat) {
            case MTLPixelFormatR8Unorm: bpp = 1; break;
            case MTLPixelFormatRG8Unorm: case MTLPixelFormatR16Float: bpp = 2; break;
            case MTLPixelFormatBGRA8Unorm: case MTLPixelFormatRGBA8Unorm: case MTLPixelFormatRGBA8Unorm_sRGB: case MTLPixelFormatBGRA8Unorm_sRGB:
            case MTLPixelFormatR32Float: case MTLPixelFormatRG16Float: bpp = 4; break;
            case MTLPixelFormatRGBA16Float: case MTLPixelFormatRG32Float: bpp = 8; break;
            case MTLPixelFormatRGBA32Float: bpp = 16; break;
            default: continue;
        }
        NSUInteger rb = t.width * bpp;
        id<MTLBuffer> buf = [[cb.device newBufferWithLength:rb * t.height options:MTLResourceStorageModeShared] autorelease];
        if (!blit) blit = [cb blitCommandEncoder];
        [blit copyFromTexture:t sourceSlice:d.colorAttachments[a].slice sourceLevel:d.colorAttachments[a].level
                 sourceOrigin:MTLOriginMake(0, 0, 0) sourceSize:MTLSizeMake(t.width, t.height, 1)
                     toBuffer:buf destinationOffset:0 destinationBytesPerRow:rb destinationBytesPerImage:rb * t.height];
        [list addObject:@[ @(pass), @(a), @(t.pixelFormat), @(t.width), @(t.height), @(rb), buf ]];
    }
    if (blit) [blit endEncoding];
    if (!ocommit) {
        Method m = class_getInstanceMethod(object_getClass(cb), @selector(commit));
        ocommit = method_getImplementation(m); method_setImplementation(m, (IMP)commitCB);
    }
}
static void commitCB(id self, SEL _cmd) {
    NSMutableArray *list = objc_getAssociatedObject(self, &kList);
    if (list.count) {
        int n = __sync_fetch_and_add(&cbCounter, 1);
        NSString *dir = [NSString stringWithUTF8String:getenv("PASSDUMP_DIR")];
        int pid = getpid();
        [list retain];
        [(id<MTLCommandBuffer>)self addCompletedHandler:^(id<MTLCommandBuffer> cb) {
            for (NSArray *e in list) {
                id<MTLBuffer> b = e[6];
                NSString *p = [NSString stringWithFormat:@"%@/%d-cb%04d-p%02d-a%@-f%@-%@x%@-r%@.raw", dir, pid, n, [e[0] intValue], e[1], e[2], e[3], e[4], e[5]];
                [[NSData dataWithBytesNoCopy:b.contents length:b.length freeWhenDone:NO] writeToFile:p atomically:NO];
            }
        }];
    }
    ((void (*)(id, SEL))ocommit)(self, _cmd);
}
static void hookCB(id cb) {
    static int done; if (done || !cb) return; done = 1;
    char b[256]; snprintf(b, sizeof b, "cb class %s", class_getName(object_getClass(cb))); logLine(b);
    for (Class k = object_getClass(cb); k; k = class_getSuperclass(k)) {
        char line[256]; snprintf(line, sizeof line, "  super %s", class_getName(k)); logLine(line);
    }
    Method m = class_getInstanceMethod(object_getClass(cb), @selector(renderCommandEncoderWithDescriptor:));
    if (m) { orced = method_getImplementation(m); method_setImplementation(m, (IMP)rced); }
}
static id cb1(id s, SEL c) { id cb = ((id (*)(id, SEL))ocb1)(s, c); hookCB(cb); return cb; }
static id cb2(id s, SEL c) { id cb = ((id (*)(id, SEL))ocb2)(s, c); hookCB(cb); return cb; }
static id cb3(id s, SEL c, id d) { id cb = ((id (*)(id, SEL, id))ocb3)(s, c, d); hookCB(cb); return cb; }
static id q1(id s, SEL c) {
    id q = ((id (*)(id, SEL))o1)(s, c);
    char b[256]; snprintf(b, sizeof b, "newCommandQueue -> %s", class_getName(object_getClass(q))); logLine(b);
    static int done;
    if (!done) {
        done = 1;
        Class k = object_getClass(q); Method m;
        if ((m = class_getInstanceMethod(k, @selector(commandBuffer)))) { ocb1 = method_getImplementation(m); method_setImplementation(m, (IMP)cb1); }
        if ((m = class_getInstanceMethod(k, @selector(commandBufferWithUnretainedReferences)))) { ocb2 = method_getImplementation(m); method_setImplementation(m, (IMP)cb2); }
        if ((m = class_getInstanceMethod(k, @selector(commandBufferWithDescriptor:)))) { ocb3 = method_getImplementation(m); method_setImplementation(m, (IMP)cb3); }
    }
    return q;
}
static id q2(id s, SEL c, NSUInteger n) { logLine("newCommandQueueWithMaxCommandBufferCount"); return ((id (*)(id, SEL, NSUInteger))o2)(s, c, n); }
static id q3(id s, SEL c) { logLine("newMTL4CommandQueue"); return ((id (*)(id, SEL))o3)(s, c); }
static void hookDevice(id d) {
    static int done;
    if (done || !d) return;
    done = 1;
    Class c = object_getClass(d);
    Method m;
    if ((m = class_getInstanceMethod(c, @selector(newCommandQueue)))) { o1 = method_getImplementation(m); method_setImplementation(m, (IMP)q1); }
    if ((m = class_getInstanceMethod(c, @selector(newCommandQueueWithMaxCommandBufferCount:)))) { o2 = method_getImplementation(m); method_setImplementation(m, (IMP)q2); }
    if ((m = class_getInstanceMethod(c, @selector(newMTL4CommandQueue)))) { o3 = method_getImplementation(m); method_setImplementation(m, (IMP)q3); }
    logLine(class_getName(c));
}
__attribute__((constructor)) static void install(void) {
    if (!getenv("PASSDUMP_DIR")) return;
    char exe[256] = {0}; snprintf(exe, sizeof exe, "start %s", getprogname()); logLine(exe);
}

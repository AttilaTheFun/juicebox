// what the CPU reads of a texture the GPU has drawn (a clear to red), by every way a program has of getting it
#import <Metal/Metal.h>
#import <TargetConditionals.h>
#if TARGET_OS_SIMULATOR
#define MTLStorageModeManaged MTLStorageModeShared
#endif
#if !TARGET_OS_SIMULATOR
#import <IOSurface/IOSurface.h>
#endif
static id<MTLDevice> dev; static id<MTLCommandQueue> queue;
static void clearTo(id<MTLTexture> t, id<MTLTexture> resolve) {
	MTLRenderPassDescriptor* p = [MTLRenderPassDescriptor renderPassDescriptor];
	p.colorAttachments[0].texture = t; p.colorAttachments[0].loadAction = MTLLoadActionClear; p.colorAttachments[0].clearColor = MTLClearColorMake(1, 0, 0, 1);
	p.colorAttachments[0].storeAction = resolve ? MTLStoreActionMultisampleResolve : MTLStoreActionStore; p.colorAttachments[0].resolveTexture = resolve;
	id<MTLCommandBuffer> b = [queue commandBuffer];
	[[b renderCommandEncoderWithDescriptor:p] endEncoding];
	[b commit]; [b waitUntilCompleted];
}
static MTLTextureDescriptor* desc(MTLStorageMode s, int mips, int samples) {
	MTLTextureDescriptor* d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm width:64 height:64 mipmapped:mips];
	d.storageMode = s; d.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
	if (samples > 1) { d.textureType = MTLTextureType2DMultisample; d.sampleCount = samples; }
	return d;
}
static void report(const char* label, const uint8_t* px) { printf("%-46s %s (%02x %02x %02x %02x)\n", label, px && px[0] == 0xff && px[3] == 0xff ? "RED" : "not red", px ? px[0] : 0, px ? px[1] : 0, px ? px[2] : 0, px ? px[3] : 0); }
static void get(const char* label, id<MTLTexture> t) {
	uint8_t px[4] = {0}; if (!t) { printf("%-46s NIL texture\n", label); return; }
	[t getBytes:px bytesPerRow:4 fromRegion:MTLRegionMake2D(32, 32, 1, 1) mipmapLevel:0]; report(label, px);
}
static void blitToBuffer(const char* label, id<MTLTexture> t) {
	id<MTLBuffer> buf = [dev newBufferWithLength:64 * 64 * 4 options:MTLResourceStorageModeShared];
	id<MTLCommandBuffer> b = [queue commandBuffer]; id<MTLBlitCommandEncoder> e = [b blitCommandEncoder];
	[e copyFromTexture:t sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0) sourceSize:MTLSizeMake(64, 64, 1) toBuffer:buf destinationOffset:0 destinationBytesPerRow:256 destinationBytesPerImage:64 * 256];
	[e endEncoding]; [b commit]; [b waitUntilCompleted];
	report(label, (const uint8_t*) buf.contents + (32 * 64 + 32) * 4);
}
static void blitToTexture(const char* label, id<MTLTexture> t, MTLStorageMode s) {
	id<MTLTexture> to = [dev newTextureWithDescriptor:desc(s, 0, 1)];
	id<MTLCommandBuffer> b = [queue commandBuffer]; id<MTLBlitCommandEncoder> e = [b blitCommandEncoder];
	[e copyFromTexture:t sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0) sourceSize:MTLSizeMake(64, 64, 1) toTexture:to destinationSlice:0 destinationLevel:0 destinationOrigin:MTLOriginMake(0, 0, 0)];
#if !TARGET_OS_SIMULATOR
	if (s == MTLStorageModeManaged) [e synchronizeResource:to];
#endif
	[e endEncoding]; [b commit]; [b waitUntilCompleted];
	get(label, to);
}
int main(void) {
	if (getenv("READBACK_OUT")) freopen(getenv("READBACK_OUT"), "w", stdout);
	setvbuf(stdout, NULL, _IONBF, 0);
	dev = MTLCreateSystemDefaultDevice(); queue = [dev newCommandQueue];
	id<MTLTexture> t;
	t = [dev newTextureWithDescriptor:desc(MTLStorageModeShared, 0, 1)]; clearTo(t, nil); get("shared, getBytes", t); blitToBuffer("shared, blit to buffer", t);
	t = [dev newTextureWithDescriptor:desc(MTLStorageModeManaged, 0, 1)]; clearTo(t, nil);
	{ id<MTLCommandBuffer> b = [queue commandBuffer]; id<MTLBlitCommandEncoder> e = [b blitCommandEncoder]; 
#if !TARGET_OS_SIMULATOR
[e synchronizeResource:t];
#endif
[e endEncoding]; [b commit]; [b waitUntilCompleted]; }
	get("managed, synchronize, getBytes", t);
	t = [dev newTextureWithDescriptor:desc(MTLStorageModePrivate, 0, 1)]; clearTo(t, nil); blitToBuffer("private, blit to buffer", t); blitToTexture("private, blit to shared texture, getBytes", t, MTLStorageModeShared); blitToTexture("private, blit to managed texture, getBytes", t, MTLStorageModeManaged);
	t = [dev newTextureWithDescriptor:desc(MTLStorageModeShared, 1, 1)]; clearTo(t, nil); get("shared with mipmaps, getBytes", t); blitToBuffer("shared with mipmaps, blit to buffer", t);
	{ id<MTLTexture> ms = [dev newTextureWithDescriptor:desc(MTLStorageModePrivate, 0, 4)]; t = [dev newTextureWithDescriptor:desc(MTLStorageModeShared, 0, 1)]; clearTo(ms, t); get("4x resolved into shared, getBytes", t); blitToBuffer("4x resolved into shared, blit to buffer", t); }
	{ id<MTLBuffer> buf = [dev newBufferWithLength:64 * 64 * 4 options:MTLResourceStorageModeShared]; MTLTextureDescriptor* d = desc(MTLStorageModeShared, 0, 1);
	  t = [buf newTextureWithDescriptor:d offset:0 bytesPerRow:256]; if (t) { clearTo(t, nil); report("over a buffer, the buffer's bytes", (const uint8_t*) buf.contents + (32 * 64 + 32) * 4); get("over a buffer, getBytes", t); } else printf("over a buffer: NIL\n"); }
	printf("device %s\n", dev.name.UTF8String);
	if (!getenv("READBACK_ALL")) return 0;
#if !TARGET_OS_SIMULATOR
	{ MTLHeapDescriptor* h = [MTLHeapDescriptor new]; h.size = 1 << 20; h.storageMode = MTLStorageModeShared; id<MTLHeap> heap = [dev newHeapWithDescriptor:h];
	  t = [heap newTextureWithDescriptor:desc(MTLStorageModeShared, 0, 1)]; if (t) { clearTo(t, nil); get("of a shared heap, getBytes", t); blitToBuffer("of a shared heap, blit to buffer", t); } else printf("of a shared heap: NIL\n");
	  h.storageMode = MTLStorageModePrivate; heap = [dev newHeapWithDescriptor:h]; t = [heap newTextureWithDescriptor:desc(MTLStorageModePrivate, 0, 1)]; if (t) { clearTo(t, nil); blitToBuffer("of a private heap, blit to buffer", t); blitToTexture("of a private heap, blit to shared, getBytes", t, MTLStorageModeShared); } else printf("of a private heap: NIL\n"); }
	{ NSDictionary* props = @{ (id) kIOSurfaceWidth: @64, (id) kIOSurfaceHeight: @64, (id) kIOSurfaceBytesPerElement: @4, (id) kIOSurfacePixelFormat: @((uint32_t) 'BGRA') };
	  IOSurfaceRef s = IOSurfaceCreate((__bridge CFDictionaryRef) props); MTLTextureDescriptor* d = desc(MTLStorageModeShared, 0, 1); d.pixelFormat = MTLPixelFormatBGRA8Unorm;
	  t = [dev newTextureWithDescriptor:d iosurface:s plane:0]; if (t) { clearTo(t, nil); IOSurfaceLock(s, kIOSurfaceLockReadOnly, NULL); const uint8_t* p = (const uint8_t*) IOSurfaceGetBaseAddress(s) + 32 * IOSurfaceGetBytesPerRow(s) + 32 * 4;
	    printf("%-46s %s (%02x %02x %02x %02x)\n", "over an IOSurface, the surface's bytes", p[2] == 0xff && p[3] == 0xff ? "RED" : "not red", p[0], p[1], p[2], p[3]); IOSurfaceUnlock(s, kIOSurfaceLockReadOnly, NULL); blitToBuffer("over an IOSurface, blit to buffer", t); } else printf("over an IOSurface: NIL\n"); }
	{ id<MTLBuffer> buf = [dev newBufferWithLength:64 * 64 * 4 options:MTLResourceStorageModeShared]; MTLTextureDescriptor* d = desc(MTLStorageModeShared, 0, 1);
	  t = [buf newTextureWithDescriptor:d offset:0 bytesPerRow:256]; if (t) { clearTo(t, nil); report("over a buffer, the buffer's bytes", (const uint8_t*) buf.contents + (32 * 64 + 32) * 4); get("over a buffer, getBytes", t); } else printf("over a buffer: NIL\n"); }
#endif
	return 0;
}

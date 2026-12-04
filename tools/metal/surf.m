// a texture over an IOSurface, cleared to red by the GPU: what the surface's own bytes say afterwards
#import <Metal/Metal.h>
#import <IOSurface/IOSurfaceRef.h>
int main(void) {
	if (getenv("READBACK_OUT")) freopen(getenv("READBACK_OUT"), "w", stdout);
	setvbuf(stdout, NULL, _IONBF, 0);
	id<MTLDevice> dev = MTLCreateSystemDefaultDevice(); id<MTLCommandQueue> queue = [dev newCommandQueue];
	printf("device %s\n", dev.name.UTF8String);
	for (int variant = 0; variant < 3; variant++) {
		int side = variant == 2 ? 192 : 64;
		NSDictionary* props = @{ (id) kIOSurfaceWidth: @(side), (id) kIOSurfaceHeight: @(side), (id) kIOSurfaceBytesPerElement: @4, (id) kIOSurfacePixelFormat: @((uint32_t) 'BGRA') };
		IOSurfaceRef s = IOSurfaceCreate((__bridge CFDictionaryRef) props);
		printf("surface %s (id %u, %zu bytes a row) base %p\n", s ? "made" : "NIL", s ? IOSurfaceGetID(s) : 0, s ? IOSurfaceGetBytesPerRow(s) : 0, s ? IOSurfaceGetBaseAddress(s) : NULL);
		if (!s) continue;
		MTLTextureDescriptor* d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:variant == 1 ? MTLPixelFormatBGRA8Unorm_sRGB : MTLPixelFormatBGRA8Unorm width:side height:side mipmapped:NO];
		d.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
		id<MTLTexture> t = [dev newTextureWithDescriptor:d iosurface:s plane:0];
		printf("texture over it %s\n", t ? "made" : "NIL");
		if (!t) continue;
		MTLRenderPassDescriptor* p = [MTLRenderPassDescriptor renderPassDescriptor];
		p.colorAttachments[0].texture = t; p.colorAttachments[0].loadAction = MTLLoadActionClear; p.colorAttachments[0].clearColor = MTLClearColorMake(1, 0, 0, 1); p.colorAttachments[0].storeAction = MTLStoreActionStore;
		id<MTLCommandBuffer> b = [queue commandBuffer]; [[b renderCommandEncoderWithDescriptor:p] endEncoding]; [b commit]; [b waitUntilCompleted];
		IOSurfaceLock(s, kIOSurfaceLockReadOnly, NULL);
		const uint8_t* px = (const uint8_t*) IOSurfaceGetBaseAddress(s) + (side / 2) * IOSurfaceGetBytesPerRow(s) + (side / 2) * 4;
		printf("variant %d (%s, %d): the surface's bytes %s (%02x %02x %02x %02x)\n", variant, variant == 1 ? "sRGB" : "plain", side, px[2] == 0xff && px[3] == 0xff ? "RED" : "not red", px[0], px[1], px[2], px[3]);
		IOSurfaceUnlock(s, kIOSurfaceLockReadOnly, NULL);
		uint8_t got[4] = {0}; [t getBytes:got bytesPerRow:4 fromRegion:MTLRegionMake2D(side / 2, side / 2, 1, 1) mipmapLevel:0];
		printf("variant %d: getBytes of the texture %s (%02x %02x %02x %02x)\n", variant, got[2] == 0xff && got[3] == 0xff ? "RED" : "not red", got[0], got[1], got[2], got[3]);
	}
	if (getenv("SURF_WAIT")) { printf("waiting\n"); sleep(30); }
	return 0;
}

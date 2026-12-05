// What the Metal plugin tells the GPU's kernel side when a program releases resources: made and released in steps a
// second apart, each of a size that is easy to find in iokitd's trace (IOKITD_TRACE in iokitd's launchd plist, then
// /tmp/iokitd.err). Found with it, 2026-12-05: the connection's trap 1 ("method 65537") with the resource's number,
// at each release and at no other time; iokitd did nothing with it, and nothing a living program had made was ever
// freed. With the trace on, iokitd now says "resource N is released" at steps 2, 4 and 6.
//   xcrun clang -fobjc-arc -framework Metal -framework Foundation -framework IOSurface -o release release.m && ./release
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#import <IOSurface/IOSurface.h>
int main(void)
{
	@autoreleasepool
	{
		id<MTLDevice> device = MTLCreateSystemDefaultDevice();
		id<MTLCommandQueue> queue = [device newCommandQueue];
		fprintf(stderr, "STEP 1 make a buffer of 0x345000 bytes\n");
		@autoreleasepool
		{
			id<MTLBuffer> buffer = [device newBufferWithLength: 0x345000 options: MTLResourceStorageModeShared];
			memset(buffer.contents, 1, 16);
			sleep(1);
			fprintf(stderr, "STEP 2 release it\n");
			buffer = nil;
		}
		sleep(1);
		fprintf(stderr, "STEP 3 make a 777 x 333 texture\n");
		@autoreleasepool
		{
			MTLTextureDescriptor* d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat: MTLPixelFormatBGRA8Unorm width: 777 height: 333 mipmapped: NO];
			d.usage = MTLTextureUsageShaderRead | MTLTextureUsageRenderTarget;
			id<MTLTexture> texture = [device newTextureWithDescriptor: d];
			id<MTLCommandBuffer> commands = [queue commandBuffer];
			id<MTLBlitCommandEncoder> blit = [commands blitCommandEncoder];
			[blit endEncoding];
			[commands commit];
			[commands waitUntilCompleted];
			sleep(1);
			fprintf(stderr, "STEP 4 release it (%lu x %lu)\n", (unsigned long) texture.width, (unsigned long) texture.height);
			texture = nil;
		}
		sleep(1);
		fprintf(stderr, "STEP 5 make a 555 x 222 surface and a texture over it\n");
		@autoreleasepool
		{
			IOSurfaceRef surface = IOSurfaceCreate((__bridge CFDictionaryRef) @{ (id) kIOSurfaceWidth: @555, (id) kIOSurfaceHeight: @222, (id) kIOSurfaceBytesPerElement: @4,
				(id) kIOSurfacePixelFormat: @((uint32_t) 'BGRA') });
			MTLTextureDescriptor* d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat: MTLPixelFormatBGRA8Unorm width: 555 height: 222 mipmapped: NO];
			id<MTLTexture> texture = [device newTextureWithDescriptor: d iosurface: surface plane: 0];
			sleep(1);
			fprintf(stderr, "STEP 6 release the texture\n");
			texture = nil;
			sleep(1);
			fprintf(stderr, "STEP 7 release the surface (ID %u)\n", IOSurfaceGetID(surface));
			CFRelease(surface);
		}
		sleep(1);
		fprintf(stderr, "STEP 8 a command buffer after it all, then the end\n");
		id<MTLCommandBuffer> commands = [queue commandBuffer];
		[commands commit];
		[commands waitUntilCompleted];
		sleep(1);
		fprintf(stderr, "STEP 9 done\n");
	}
	return 0;
}

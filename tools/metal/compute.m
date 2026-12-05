// What compute kernels write into textures, and whether it is still there in a later command buffer:
//   1. a plain kernel writes red into a shared 128 by 64 RGBA16Float texture of two levels: read with getBytes at
//      once, and again after a second command buffer has drawn from the texture (a blit to another texture);
//   2. an imageblock kernel (every thread stores its cell, one thread writes the slice to the texture: how
//      CoreAnimation's blurs are written, variable_blur_copy_base_mip_compute under a Mac's Dock) copies a texture.
// Every line should say RED. 2026-12-05: the Dock's glass was black because iokitd sent the program's memory for a
// kernel's result over it before the next pass drew from it.
//   xcrun clang -fobjc-arc -framework Metal -framework Foundation -o compute compute.m && ./compute
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>

static NSString* const kSource = @"#include <metal_stdlib>\n"
	"using namespace metal;\n"
	"kernel void fill(texture2d<half, access::write> out, ushort2 gid [[thread_position_in_grid]])\n"
	"{ out.write(half4(1, 0, 0, 1), gid); }\n"
	"struct Cell { half4 color; };\n"
	"kernel void copy(texture2d<half> source, texture2d<half, access::write> out, imageblock<Cell, imageblock_layout_explicit> block,\n"
	"	ushort2 lid [[thread_position_in_threadgroup]], ushort2 group [[threadgroup_position_in_grid]], ushort2 size [[threads_per_threadgroup]])\n"
	"{\n"
	"	ushort2 at = group * size;\n"
	"	threadgroup_imageblock Cell* cell = block.data(lid);\n"
	"	cell->color = source.read(at + lid);\n"
	"	threadgroup_barrier(mem_flags::mem_threadgroup_imageblock);\n"
	"	if (lid.x == 0 && lid.y == 0)\n"
	"		out.write(block.slice(cell->color, size), at);\n"
	"}\n";

static const char* color(id<MTLTexture> texture, NSUInteger x, NSUInteger y)
{
	uint16_t pixel[4] = { 0, 0, 0, 0 }; // halves: 1.0 is 0x3c00
	[texture getBytes: pixel bytesPerRow: 8 fromRegion: MTLRegionMake2D(x, y, 1, 1) mipmapLevel: 0];
	static char said[64];
	if (pixel[0] == 0x3c00 && pixel[1] == 0 && pixel[2] == 0 && pixel[3] == 0x3c00)
		return "RED";
	snprintf(said, sizeof(said), "%04x %04x %04x %04x", pixel[0], pixel[1], pixel[2], pixel[3]);
	return said;
}

int main(void)
{
	@autoreleasepool
	{
		id<MTLDevice> device = MTLCreateSystemDefaultDevice();
		id<MTLCommandQueue> queue = [device newCommandQueue];
		NSError* error = nil;
		id<MTLLibrary> library = [device newLibraryWithSource: kSource options: nil error: &error];
		if (!library) { printf("no library: %s\n", error.localizedDescription.UTF8String); return 1; }
		MTLTextureDescriptor* d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat: MTLPixelFormatRGBA16Float width: 128 height: 64 mipmapped: NO];
		d.mipmapLevelCount = 2;
		d.usage = MTLTextureUsageShaderRead | MTLTextureUsageShaderWrite | MTLTextureUsageRenderTarget;
		d.storageMode = MTLStorageModeShared;
		id<MTLTexture> first = [device newTextureWithDescriptor: d], second = [device newTextureWithDescriptor: d], third = [device newTextureWithDescriptor: d];

		id<MTLComputePipelineState> fill = [device newComputePipelineStateWithFunction: [library newFunctionWithName: @"fill"] error: &error];
		if (!fill) { printf("no fill pipeline: %s\n", error.localizedDescription.UTF8String); return 1; }
		id<MTLCommandBuffer> commands = [queue commandBuffer];
		id<MTLComputeCommandEncoder> compute = [commands computeCommandEncoder];
		[compute setComputePipelineState: fill];
		[compute setTexture: first atIndex: 0];
		[compute dispatchThreadgroups: MTLSizeMake(8, 4, 1) threadsPerThreadgroup: MTLSizeMake(16, 16, 1)];
		[compute endEncoding];
		[commands commit];
		[commands waitUntilCompleted];
		printf("plain kernel, at once: %s, the far corner %s\n", color(first, 3, 3), color(first, 120, 60));

		commands = [queue commandBuffer];
		id<MTLBlitCommandEncoder> blit = [commands blitCommandEncoder];
		[blit copyFromTexture: first sourceSlice: 0 sourceLevel: 0 sourceOrigin: MTLOriginMake(0, 0, 0) sourceSize: MTLSizeMake(128, 64, 1)
			toTexture: second destinationSlice: 0 destinationLevel: 0 destinationOrigin: MTLOriginMake(0, 0, 0)];
		[blit endEncoding];
		[commands commit];
		[commands waitUntilCompleted];
		printf("plain kernel, drawn from in a later command buffer: the copy %s, the texture itself %s\n", color(second, 3, 3), color(first, 3, 3));

		MTLComputePipelineDescriptor* described = [[MTLComputePipelineDescriptor alloc] init];
		described.computeFunction = [library newFunctionWithName: @"copy"];
		id<MTLComputePipelineState> copy = [device newComputePipelineStateWithDescriptor: described options: 0 reflection: nil error: &error];
		if (!copy) { printf("no imageblock pipeline: %s\n", error.localizedDescription.UTF8String); return 1; }
		commands = [queue commandBuffer];
		compute = [commands computeCommandEncoder];
		[compute setComputePipelineState: copy];
		[compute setTexture: first atIndex: 0];
		[compute setTexture: third atIndex: 1];
		[compute setImageblockWidth: 32 height: 32];
		[compute dispatchThreadgroups: MTLSizeMake(4, 2, 1) threadsPerThreadgroup: MTLSizeMake(32, 32, 1)];
		[compute endEncoding];
		[commands commit];
		[commands waitUntilCompleted];
		printf("imageblock kernel, at once: %s, the far corner %s\n", color(third, 3, 3), color(third, 120, 60));
		commands = [queue commandBuffer];
		blit = [commands blitCommandEncoder];
		[blit copyFromTexture: third sourceSlice: 0 sourceLevel: 0 sourceOrigin: MTLOriginMake(0, 0, 0) sourceSize: MTLSizeMake(128, 64, 1)
			toTexture: second destinationSlice: 0 destinationLevel: 0 destinationOrigin: MTLOriginMake(0, 0, 0)];
		[blit endEncoding];
		[commands commit];
		[commands waitUntilCompleted];
		printf("imageblock kernel, drawn from in a later command buffer: the copy %s, the texture itself %s\n", color(second, 100, 50), color(third, 100, 50));
	}
	return 0;
}

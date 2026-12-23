// A freed Metal buffer's or texture's memory leaves the process, however many are made: 2,000 buffers one after another
// (or as many as the argument says: their numbers ran out at 57,344), then 300 buffers and 100 textures at once,
// 10 times, and after all that the GPU still copies the right bytes. Ours kept the memory of every one until the process ended.
// clang -fobjc-arc -framework Foundation -framework Metal. Exits 0 if the memory is back and every copy was right.
#import <Metal/Metal.h>
#include <mach/mach.h>
#include <mach/mach_vm.h>

// megabytes of the process that are mapped and not shared with everyone (a Mac: Metal's own; here: files of iokitd's)
static double mapped(int* regions)
{
	mach_vm_address_t at = 0;
	mach_vm_size_t size = 0, all = 0;
	for (*regions = 0;; at += size, ++*regions)
	{
		vm_region_basic_info_data_64_t info;
		mach_msg_type_number_t count = VM_REGION_BASIC_INFO_COUNT_64;
		mach_port_t object;
		if (mach_vm_region(mach_task_self(), &at, &size, VM_REGION_BASIC_INFO_64, (vm_region_info_t) &info, &count, &object) != KERN_SUCCESS)
			return all / 1048576.0;
		if (size < 256 << 20)
			all += size;
	}
}

static int copies(id<MTLDevice> device, id<MTLCommandQueue> queue, int seed)
{
	id<MTLBuffer> from = [device newBufferWithLength:65536 options:MTLResourceStorageModeShared];
	id<MTLBuffer> to = [device newBufferWithLength:65536 options:MTLResourceStorageModeShared];
	for (int i = 0; i < 65536; i++)
		((uint8_t*) from.contents)[i] = (uint8_t) (i * 7 + seed);
	id<MTLCommandBuffer> commands = [queue commandBuffer];
	id<MTLBlitCommandEncoder> blit = [commands blitCommandEncoder];
	[blit copyFromBuffer:from sourceOffset:0 toBuffer:to destinationOffset:0 size:65536];
	[blit endEncoding];
	[commands commit];
	[commands waitUntilCompleted];
	return memcmp(from.contents, to.contents, 65536) == 0;
}

int main(int argc, char** argv)
{
	int many = argc > 1 ? atoi(argv[1]) : 2000;
	int wrong = 0, missing = 0, before, after;
	@autoreleasepool
	{
		id<MTLDevice> device = MTLCreateSystemDefaultDevice();
		id<MTLCommandQueue> queue = [device newCommandQueue];
		if (!queue)
			return puts("no Metal"), 2;
		for (int i = 0; i < 5; i++)
			@autoreleasepool { wrong += !copies(device, queue, i); }
		double start = mapped(&before);
		for (int i = 0; i < many; i++)
			@autoreleasepool { missing += [device newBufferWithLength:16384 options:0] == nil; }
		MTLTextureDescriptor* d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:256 height:256 mipmapped:NO];
		for (int round = 0; round < 10; round++)
			@autoreleasepool
			{
				NSMutableArray* all = [NSMutableArray new];
				for (int i = 0; i < 300; i++)
				{
					id<MTLBuffer> b = [device newBufferWithLength:1 << 20 options:0];
					missing += b == nil;
					if (b)
						memset(b.contents, round, 4096), [all addObject:b];
				}
				for (int i = 0; i < 100; i++)
				{
					id<MTLTexture> t = [device newTextureWithDescriptor:d];
					missing += t == nil;
					if (t)
						[all addObject:t];
				}
				wrong += !copies(device, queue, round);
			}
		for (int i = 0; i < 50; i++)
			@autoreleasepool { wrong += !copies(device, queue, i); }
		double end = mapped(&after);
		printf("%.0f MB in %d regions before, %.0f MB in %d after; %d not made, %d copies wrong\n", start, before, end, after, missing, wrong);
		return missing || wrong || end > start + 100 || after > before + 200;
	}
}

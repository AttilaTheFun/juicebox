// Buffers over the program's own memory (newBufferWithBytesNoCopy), as CoreSimulator's Metal host makes every buffer of a
// simulated device: are the GPU's results there when the program hears that it is done, and does what the program
// writes beside them stay?
// Two threads, a queue each, submit a kernel that writes 16 bytes, in a buffer of 256 KB both use (their places take
// turns within a page); the completed handler looks at them at once (early: not there yet) and again when all is done (lost:
// they never came). Before each submission the thread writes the 16 bytes behind the kernel's, and looks at the end whether
// they are as it wrote them (overwritten). Some large buffers beside it make the copying long, where memory is kept in
// step by copying (juicebox's applehost, own_buffers).
// On a Mac all three are 0, always.
//   xcrun clang -fobjc-arc -framework Metal -framework Foundation -o own-memory own-memory.m && ./own-memory [rounds]
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include <mach/mach.h>
#include <stdatomic.h>

enum { kRing = 256 * 1024, kStep = 64, kLarge = 8, kLargeSize = 8 * 1024 * 1024 };

static NSString* const kSource = @"#include <metal_stdlib>\n"
	"using namespace metal;\n"
	"kernel void answer(device uint4* out [[buffer(0)]], constant uint& value [[buffer(1)]]) { *out = uint4(value, value + 1, value + 2, value + 3); }\n";

static void* pages(size_t size)
{
	vm_address_t address = 0;
	if (vm_allocate(mach_task_self(), &address, size, VM_FLAGS_ANYWHERE) != KERN_SUCCESS)
		abort();
	return (void*) address;
}

static bool is(const uint32_t* at, uint32_t value) { return at[0] == value && at[1] == value + 1 && at[2] == value + 2 && at[3] == value + 3; }

int main(int argc, char** argv)
{
	@autoreleasepool
	{
		const uint32_t rounds = argc > 1 ? (uint32_t) atoi(argv[1]) : 2000;
		if (rounds == 0 || rounds > kRing / kStep) { printf("rounds: 1 to %d\n", kRing / kStep); return 2; }
		id<MTLDevice> device = MTLCreateSystemDefaultDevice();
		NSError* error = nil;
		id<MTLLibrary> library = [device newLibraryWithSource: kSource options: nil error: &error];
		id<MTLComputePipelineState> answer = library ? [device newComputePipelineStateWithFunction: [library newFunctionWithName: @"answer"] error: &error] : nil;
		if (!answer) { printf("no pipeline: %s\n", error.localizedDescription.UTF8String); return 1; }
		NSMutableArray* large = [NSMutableArray array];
		for (int i = 0; i < kLarge; i++)
			[large addObject: [device newBufferWithBytesNoCopy: pages(kLargeSize) length: kLargeSize options: MTLResourceStorageModeShared deallocator: nil]];
		uint32_t* ring = pages(kRing);
		id<MTLBuffer> buffer = [device newBufferWithBytesNoCopy: ring length: kRing options: MTLResourceStorageModeShared deallocator: nil];
		__block atomic_uint early = 0, failed = 0;
		uint32_t* words = ring;
		dispatch_group_t handlers = dispatch_group_create();
		dispatch_apply(2, dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^(size_t thread) {
			id<MTLCommandQueue> queue = [device newCommandQueue];
			for (uint32_t i = (uint32_t) thread; i < rounds; i += 2)
				@autoreleasepool
				{
					uint32_t value = 0x40000000 + i * 16, *mine = words + i * kStep / 4;
					for (int k = 0; k < 4; k++)
						mine[4 + k] = ~value - k;
					id<MTLCommandBuffer> commands = [queue commandBuffer];
					id<MTLComputeCommandEncoder> compute = [commands computeCommandEncoder];
					[compute setComputePipelineState: answer];
					[compute setBuffer: buffer offset: i * kStep atIndex: 0];
					[compute setBytes: &value length: 4 atIndex: 1];
					[compute dispatchThreadgroups: MTLSizeMake(1, 1, 1) threadsPerThreadgroup: MTLSizeMake(1, 1, 1)];
					[compute endEncoding];
					dispatch_group_enter(handlers);
					[commands addCompletedHandler: ^(id<MTLCommandBuffer> done) {
						if (!is(mine, value))
							atomic_fetch_add(&early, 1);
						if (done.status != MTLCommandBufferStatusCompleted)
							atomic_fetch_add(&failed, 1);
						dispatch_group_leave(handlers);
					}];
					[commands commit];
					// (two at a time on each queue)
					if (i % 4 >= 2)
						[commands waitUntilCompleted];
				}
		});
		dispatch_group_wait(handlers, DISPATCH_TIME_FOREVER);
		usleep(200000);
		uint32_t lost = 0, overwritten = 0;
		for (uint32_t i = 0; i < rounds; i++)
		{
			uint32_t value = 0x40000000 + i * 16, *at = ring + i * kStep / 4;
			lost += !is(at, value);
			overwritten += at[4] != ~value || at[5] != ~value - 1 || at[6] != ~value - 2 || at[7] != ~value - 3;
		}
		bool right = !early && !lost && !overwritten && !failed;
		printf("%u submissions: %u failed, %u early, %u lost, %u overwritten: %s\n", rounds, (unsigned) failed, (unsigned) early, lost, overwritten, right ? "right" : "WRONG");
		return right ? 0 : 1;
	}
}

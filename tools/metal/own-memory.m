// Buffers over the program's own memory (newBufferWithBytesNoCopy), as CoreSimulator's Metal host makes every buffer of a
// simulated device: are the GPU's results there when the program hears that it is done, and does what the program
// writes beside them stay?
// Two threads, a queue each, submit a kernel that writes 16 bytes, in a buffer of 256 KB both use (their places take
// turns within a page); the completed handler looks at them at once (early: not there yet) and again when all is done (lost:
// they never came). Before each submission the thread writes the 16 bytes behind the kernel's, and looks at the end whether
// they are as it wrote them (overwritten). One of them commits its command buffers in pairs, the second first, which submits
// both at once, by another call than a single one. A third thread sends the two a signal all along, which interrupts
// those calls. Some large buffers beside it make the copying long, where memory is kept in
// step by copying (juicebox's applehost, own_buffers).
// On a Mac all three are 0, always.
//   xcrun clang -fobjc-arc -framework Metal -framework Foundation -o own-memory own-memory.m && ./own-memory [rounds]
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include <mach/mach.h>
#include <pthread.h>
#include <signal.h>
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

static id<MTLDevice> device;
static id<MTLComputePipelineState> answer;
static id<MTLBuffer> buffer;
static uint32_t* words;
static dispatch_group_t handlers;
static atomic_uint early, failed, handled;
static atomic_bool finished;
static pthread_mutex_t alive = PTHREAD_MUTEX_INITIALIZER; // (held while a thread is sent a signal, or says that it ends)
static bool ended[2];

static void handler(int number) { atomic_fetch_add(&handled, 1); }

static void* signals(void* argument)
{
	pthread_t* threads = argument;
	while (!atomic_load(&finished))
	{
		pthread_mutex_lock(&alive);
		for (int i = 0; i < 2; i++)
			if (!ended[i])
				pthread_kill(threads[i], SIGUSR1);
		pthread_mutex_unlock(&alive);
		usleep(300);
	}
	return NULL;
}

static id<MTLCommandBuffer> round_of(id<MTLCommandQueue> queue, uint32_t i)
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
	return commands;
}

static void* submit(void* argument)
{
	uintptr_t thread = (uintptr_t) argument & 1;
	uint32_t rounds = (uint32_t) ((uintptr_t) argument >> 1);
	id<MTLCommandQueue> queue = [device newCommandQueue];
	// (two at a time: one after the other, or both at once)
	for (uint32_t i = (uint32_t) thread; i + 2 < rounds + 2; i += 4)
		@autoreleasepool
		{
			id<MTLCommandBuffer> first = round_of(queue, i), second = i + 2 < rounds ? round_of(queue, i + 2) : nil;
			if (thread && second)
			{
				[first enqueue];
				[second enqueue];
				[second commit];
				[first commit];
			}
			else
			{
				[first commit];
				[second commit];
			}
			[second ?: first waitUntilCompleted];
		}
	pthread_mutex_lock(&alive);
	ended[thread] = true;
	pthread_mutex_unlock(&alive);
	return NULL;
}

int main(int argc, char** argv)
{
	@autoreleasepool
	{
		const uint32_t rounds = argc > 1 ? (uint32_t) atoi(argv[1]) : 2000;
		if (rounds == 0 || rounds > kRing / kStep) { printf("rounds: 1 to %d\n", kRing / kStep); return 2; }
		device = MTLCreateSystemDefaultDevice();
		NSError* error = nil;
		id<MTLLibrary> library = [device newLibraryWithSource: kSource options: nil error: &error];
		answer = library ? [device newComputePipelineStateWithFunction: [library newFunctionWithName: @"answer"] error: &error] : nil;
		if (!answer) { printf("no pipeline: %s\n", error.localizedDescription.UTF8String); return 1; }
		NSMutableArray* large = [NSMutableArray array];
		for (int i = 0; i < kLarge; i++)
			[large addObject: [device newBufferWithBytesNoCopy: pages(kLargeSize) length: kLargeSize options: MTLResourceStorageModeShared deallocator: nil]];
		uint32_t* ring = pages(kRing);
		buffer = [device newBufferWithBytesNoCopy: ring length: kRing options: MTLResourceStorageModeShared deallocator: nil];
		words = ring;
		handlers = dispatch_group_create();
		signal(SIGUSR1, handler);
		pthread_t threads[2], pest;
		for (uintptr_t i = 0; i < 2; i++)
			pthread_create(&threads[i], NULL, submit, (void*) (i | (uintptr_t) rounds << 1));
		pthread_create(&pest, NULL, signals, threads);
		for (int i = 0; i < 2; i++)
			pthread_join(threads[i], NULL);
		dispatch_group_wait(handlers, DISPATCH_TIME_FOREVER);
		atomic_store(&finished, true);
		pthread_join(pest, NULL);
		usleep(200000);
		uint32_t lost = 0, overwritten = 0;
		for (uint32_t i = 0; i < rounds; i++)
		{
			uint32_t value = 0x40000000 + i * 16, *at = ring + i * kStep / 4;
			lost += !is(at, value);
			overwritten += at[4] != ~value || at[5] != ~value - 1 || at[6] != ~value - 2 || at[7] != ~value - 3;
		}
		bool right = !early && !lost && !overwritten && !failed && handled;
		printf("%u submissions: %u failed, %u early, %u lost, %u overwritten (%u signals): %s\n", rounds, (unsigned) failed, (unsigned) early, lost, overwritten, (unsigned) handled, right ? "right" : "WRONG");
		return right ? 0 : 1;
	}
}

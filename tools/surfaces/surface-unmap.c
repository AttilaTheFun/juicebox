// What releasing the last reference of an IOSurface does to its memory in this process: a Mac's kernel unmaps it.
//
//     clang -framework IOSurface -framework CoreFoundation -o surface-unmap surface-unmap.c && ./surface-unmap
#include <CoreFoundation/CoreFoundation.h>
#include <IOSurface/IOSurface.h>
#include <mach/mach.h>
#include <mach/mach_vm.h>
#include <stdio.h>

static const char* mapped(void* address)
{
	mach_vm_address_t at = (mach_vm_address_t) address;
	mach_vm_size_t size = 0;
	vm_region_basic_info_data_64_t info;
	mach_msg_type_number_t count = VM_REGION_BASIC_INFO_COUNT_64;
	mach_port_t object = MACH_PORT_NULL;
	if (mach_vm_region(mach_task_self(), &at, &size, VM_REGION_BASIC_INFO_64, (vm_region_info_t) &info, &count, &object) != 0)
		return "not mapped";
	return at <= (mach_vm_address_t) address ? "mapped" : "not mapped";
}

static IOSurfaceRef make(int side)
{
	const void* keys[] = {kIOSurfaceWidth, kIOSurfaceHeight, kIOSurfaceBytesPerElement};
	int four = 4;
	const void* values[] = {CFNumberCreate(NULL, kCFNumberIntType, &side), CFNumberCreate(NULL, kCFNumberIntType, &side),
		CFNumberCreate(NULL, kCFNumberIntType, &four)};
	CFDictionaryRef properties = CFDictionaryCreate(NULL, keys, values, 3, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
	IOSurfaceRef surface = IOSurfaceCreate(properties);
	CFRelease(properties);
	return surface;
}

int main(void)
{
	IOSurfaceRef surface = make(1024);
	char* base = IOSurfaceGetBaseAddress(surface);
	IOSurfaceLock(surface, 0, NULL);
	base[0] = 1;
	IOSurfaceUnlock(surface, 0, NULL);
	printf("made: %s\n", mapped(base));
	IOSurfaceRef again = IOSurfaceLookup(IOSurfaceGetID(surface));
	CFRelease(surface);
	printf("released, another reference held: %s\n", mapped(base));
	if (again)
		CFRelease(again);
	printf("all released: %s\n", mapped(base));

	surface = make(1024);
	base = IOSurfaceGetBaseAddress(surface);
	mach_port_t port = IOSurfaceCreateMachPort(surface);
	CFRelease(surface);
	printf("released, a port held: %s\n", mapped(base));
	surface = IOSurfaceLookupFromMachPort(port);
	printf("looked up by the port: %s\n", surface ? mapped(IOSurfaceGetBaseAddress(surface)) : "no surface");
	mach_port_deallocate(mach_task_self(), port);
	if (surface)
	{
		base = IOSurfaceGetBaseAddress(surface);
		CFRelease(surface);
		printf("released again, no port: %s\n", mapped(base));
	}

	// 3,000 of 4 MB, one after another: 12 GB, if they stay
	for (int i = 0; i < 3000; i++)
	{
		surface = make(1024);
		if (!surface)
			return printf("no surface at %d\n", i), 1;
		CFRelease(surface);
	}
	mach_task_basic_info_data_t info;
	mach_msg_type_number_t count = MACH_TASK_BASIC_INFO_COUNT;
	task_info(mach_task_self(), MACH_TASK_BASIC_INFO, (task_info_t) &info, &count);
	printf("3,000 made and released: %s\n", info.resident_size < 200 << 20 ? "memory given back" : "MEMORY KEPT");
	return 0;
}

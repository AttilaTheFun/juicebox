// What a program tells IOSurfaceRoot over a surface's life: made, looked up a second time, each let go, a second
// apart, and once more with a use count taken. With IOKITD_TRACE, /tmp/iokitd.err says what arrived at each step.
// Seen, 2026-12-05: selector 0 when it is made; nothing for a second lookup in the same program or for the release
// of all but the last reference; traps 0 and 1 for the use count; traps 4 and then 5 when the last reference is
// released, and no selector 1. After that a lookup still finds the surface for a while (iokitd frees one that nobody
// has held for half a minute).
//   xcrun clang -fobjc-arc -framework Foundation -framework IOSurface -o life life.m && ./life
#import <Foundation/Foundation.h>
#import <IOSurface/IOSurface.h>
#include <unistd.h>
static void step(const char* what) { fprintf(stderr, "STEP %s\n", what); usleep(700000); }
int main(void)
{
	IOSurfaceRef surface = IOSurfaceCreate((__bridge CFDictionaryRef) @{ (id) kIOSurfaceWidth: @321, (id) kIOSurfaceHeight: @123, (id) kIOSurfaceBytesPerElement: @4 });
	uint32_t id = IOSurfaceGetID(surface);
	fprintf(stderr, "surface %u\n", id);
	step("1 made");
	IOSurfaceRef again = IOSurfaceLookup(id);
	step("2 looked up again");
	IOSurfaceIncrementUseCount(surface);
	step("3 use count up");
	IOSurfaceDecrementUseCount(surface);
	step("4 use count down");
	CFRelease(again);
	step("5 the second reference released");
	CFRelease(surface);
	step("6 the first reference released");
	IOSurfaceRef late = IOSurfaceLookup(id);
	fprintf(stderr, "looked up after both were released: %s\n", late ? "still there" : "gone");
	step("7 end");
	return 0;
}

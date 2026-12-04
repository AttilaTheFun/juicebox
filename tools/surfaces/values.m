// Does what one program sets on an IOSurface reach another? The parent makes a global surface, sets a value and
// the color space on it, and starts itself again with the surface's ID; the child looks the surface up and asks.
//   clang -fobjc-arc -framework Foundation -framework IOSurface -framework CoreGraphics -o values values.m && ./values
#import <Foundation/Foundation.h>
#import <IOSurface/IOSurface.h>
#import <CoreGraphics/CoreGraphics.h>
#include <spawn.h>
#include <sys/wait.h>
extern char** environ;

int main(int argc, char** argv)
{
	@autoreleasepool
	{
		if (argc > 1)
		{
			IOSurfaceRef surface = IOSurfaceLookup((IOSurfaceID) atoi(argv[1]));
			if (!surface) { printf("child: no surface %s\n", argv[1]); return 1; }
			CFTypeRef value = IOSurfaceCopyValue(surface, CFSTR("JuiceboxTest"));
			CFTypeRef space = IOSurfaceCopyValue(surface, kIOSurfaceColorSpace);
			CFDictionaryRef all = IOSurfaceCopyAllValues(surface);
			printf("child: %zu by %zu; JuiceboxTest = %s; color space = %s; all values: %ld\n", IOSurfaceGetWidth(surface), IOSurfaceGetHeight(surface),
				value ? [[(__bridge id) value description] UTF8String] : "nil", space ? "set" : "nil", all ? (long) CFDictionaryGetCount(all) : -1);
			return 0;
		}
		NSDictionary* properties = @{ (id) kIOSurfaceWidth: @64, (id) kIOSurfaceHeight: @32, (id) kIOSurfaceBytesPerElement: @4, (id) kIOSurfacePixelFormat: @((uint32_t) 'BGRA'),
			(id) kIOSurfaceIsGlobal: @YES };
		IOSurfaceRef surface = IOSurfaceCreate((__bridge CFDictionaryRef) properties);
		if (!surface) { printf("parent: no surface\n"); return 1; }
		IOSurfaceSetValue(surface, CFSTR("JuiceboxTest"), CFSTR("hello"));
		CGColorSpaceRef srgb = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
		CFPropertyListRef list = CGColorSpaceCopyPropertyList(srgb);
		if (list) IOSurfaceSetValue(surface, kIOSurfaceColorSpace, list);
		CFTypeRef own = IOSurfaceCopyValue(surface, CFSTR("JuiceboxTest"));
		printf("parent: surface %u; its own read of JuiceboxTest = %s\n", IOSurfaceGetID(surface), own ? [[(__bridge id) own description] UTF8String] : "nil");
		fflush(stdout);
		char number[16]; snprintf(number, sizeof(number), "%u", IOSurfaceGetID(surface));
		char* arguments[] = { argv[0], number, NULL };
		pid_t child = 0; int status = 0;
		if (posix_spawn(&child, argv[0], NULL, NULL, arguments, environ) == 0) waitpid(child, &status, 0);
		return 0;
	}
}

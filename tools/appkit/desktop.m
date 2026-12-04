// A still desktop picture, the same on every machine, for comparing a container's desktop with a Mac's: the default
// wallpaper is a dynamic one (its picture depends on the time of day). Draws a 1920 by 1200 picture (gradients,
// circles, a grid) into the PNG named, and makes it the desktop picture of every screen.
//   clang -fobjc-arc -framework Cocoa -o desktop desktop.m && ./desktop /Users/Shared/juicebox-desktop.png
// For a like-for-like screenshot, also (as the user): an empty Dock, no desktop icons, no desktop widgets:
//   defaults write com.apple.dock persistent-apps -array; defaults write com.apple.dock persistent-others -array
//   defaults write com.apple.dock show-recents -bool false; killall Dock
//   defaults write com.apple.finder CreateDesktop -bool false; killall Finder
//   defaults write com.apple.WindowManager StandardHideWidgets -bool true
#import <Cocoa/Cocoa.h>

int main(int argc, char** argv)
{
	@autoreleasepool
	{
		if (argc < 2) { fprintf(stderr, "desktop <picture.png>\n"); return 2; }
		const int width = 1920, height = 1200;
		NSBitmapImageRep* picture = [[NSBitmapImageRep alloc] initWithBitmapDataPlanes: NULL pixelsWide: width pixelsHigh: height bitsPerSample: 8 samplesPerPixel: 4
			hasAlpha: YES isPlanar: NO colorSpaceName: NSDeviceRGBColorSpace bytesPerRow: width * 4 bitsPerPixel: 32];
		picture = [picture bitmapImageRepByRetaggingWithColorSpace: [NSColorSpace sRGBColorSpace]];
		[NSGraphicsContext saveGraphicsState];
		NSGraphicsContext.currentContext = [NSGraphicsContext graphicsContextWithBitmapImageRep: picture];
		NSGradient* sky = [[NSGradient alloc] initWithColors: @[ [NSColor colorWithSRGBRed: 0.10 green: 0.16 blue: 0.38 alpha: 1],
			[NSColor colorWithSRGBRed: 0.55 green: 0.35 blue: 0.55 alpha: 1], [NSColor colorWithSRGBRed: 0.98 green: 0.70 blue: 0.35 alpha: 1] ]];
		[sky drawInRect: NSMakeRect(0, 0, width, height) angle: 90];
		for (int i = 0; i < 9; i++)
		{
			[[NSColor colorWithSRGBRed: 0.1 + 0.1 * i green: 0.9 - 0.08 * i blue: (i % 3) * 0.4 alpha: 0.85] setFill];
			[[NSBezierPath bezierPathWithOvalInRect: NSMakeRect(120 + i * 200, 380 + (i % 2) * 160, 150, 150)] fill];
		}
		[[NSColor colorWithSRGBRed: 1 green: 1 blue: 1 alpha: 0.25] setStroke];
		for (int x = 0; x <= width; x += 160)
			[NSBezierPath strokeLineFromPoint: NSMakePoint(x + 0.5, 0) toPoint: NSMakePoint(x + 0.5, height)];
		for (int y = 0; y <= height; y += 160)
			[NSBezierPath strokeLineFromPoint: NSMakePoint(0, y + 0.5) toPoint: NSMakePoint(width, y + 0.5)];
		[NSGraphicsContext restoreGraphicsState];
		NSString* path = @(argv[1]);
		if (![[picture representationUsingType: NSBitmapImageFileTypePNG properties: @{}] writeToFile: path atomically: YES])
		{
			fprintf(stderr, "desktop: could not write %s\n", argv[1]);
			return 1;
		}
		int failed = 0;
		for (NSScreen* screen in NSScreen.screens)
		{
			NSError* error = nil;
			if (![NSWorkspace.sharedWorkspace setDesktopImageURL: [NSURL fileURLWithPath: path] forScreen: screen
				options: @{ NSWorkspaceDesktopImageScalingKey: @(NSImageScaleAxesIndependently) } error: &error])
			{
				fprintf(stderr, "desktop: %s\n", error.localizedDescription.UTF8String);
				failed = 1;
			}
		}
		printf("desktop: %s on %lu screen(s)%s\n", argv[1], (unsigned long) NSScreen.screens.count, failed ? ", not set on all" : "");
		return failed;
	}
}

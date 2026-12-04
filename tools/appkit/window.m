// A window with things a Mac app draws, for comparing a container's macOS with a Mac's pixel by pixel: color
// patches, a gradient, text at several sizes, standard controls, a rounded shape with a shadow. It writes its
// window's number to the path given and stays for the seconds given; the fixture holds still (no caret, no focus
// ring, a fixed appearance).
//   clang -fobjc-arc -framework Cocoa -o window window.m && ./window /tmp/window-id.txt 60 &
//   screencapture -x -o -l $(cat /tmp/window-id.txt) window.png     (-o: without the window's shadow)
#import <Cocoa/Cocoa.h>

@interface Patches : NSView
@end

@implementation Patches
- (BOOL)isFlipped { return YES; }
- (void)drawRect:(NSRect)dirty
{
	[[NSColor colorWithSRGBRed: 0.96 green: 0.96 blue: 0.97 alpha: 1] setFill];
	NSRectFill(self.bounds);
	const CGFloat colors[12][3] = { { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 }, { 1, 1, 0 }, { 0, 1, 1 }, { 1, 0, 1 }, { 0, 0, 0 }, { 0.25, 0.25, 0.25 }, { 0.5, 0.5, 0.5 },
		{ 0.75, 0.75, 0.75 }, { 1, 1, 1 }, { 0.2, 0.4, 0.8 } };
	for (int i = 0; i < 12; i++)
	{
		[[NSColor colorWithSRGBRed: colors[i][0] green: colors[i][1] blue: colors[i][2] alpha: 1] setFill];
		NSRectFill(NSMakeRect(20 + i * 62, 20, 56, 56));
	}
	NSGradient* gradient = [[NSGradient alloc] initWithStartingColor: [NSColor colorWithSRGBRed: 0.1 green: 0.2 blue: 0.7 alpha: 1]
		endingColor: [NSColor colorWithSRGBRed: 1 green: 0.6 blue: 0.1 alpha: 1]];
	[gradient drawInRect: NSMakeRect(20, 90, 738, 40) angle: 0];
	CGFloat sizes[5] = { 11, 13, 17, 24, 34 };
	CGFloat y = 145;
	for (int i = 0; i < 5; i++)
	{
		NSDictionary* attributes = @{ NSFontAttributeName: [NSFont systemFontOfSize: sizes[i] weight: i == 3 ? NSFontWeightSemibold : NSFontWeightRegular],
			NSForegroundColorAttributeName: [NSColor colorWithSRGBRed: 0.1 green: 0.1 blue: 0.12 alpha: 1] };
		[@"The quick brown fox jumps over the lazy dog 0123456789" drawAtPoint: NSMakePoint(20, y) withAttributes: attributes];
		y += sizes[i] * 1.5;
	}
	// a rounded shape with a shadow, and a half-transparent one over the patches' background
	[NSGraphicsContext saveGraphicsState];
	NSShadow* shadow = [[NSShadow alloc] init];
	shadow.shadowColor = [NSColor colorWithSRGBRed: 0 green: 0 blue: 0 alpha: 0.4];
	shadow.shadowBlurRadius = 12;
	shadow.shadowOffset = NSMakeSize(0, -4);
	[shadow set];
	[[NSColor colorWithSRGBRed: 1 green: 1 blue: 1 alpha: 1] setFill];
	[[NSBezierPath bezierPathWithRoundedRect: NSMakeRect(520, 300, 220, 120) xRadius: 18 yRadius: 18] fill];
	[NSGraphicsContext restoreGraphicsState];
	[[NSColor colorWithSRGBRed: 0.9 green: 0.2 blue: 0.3 alpha: 0.5] setFill];
	[[NSBezierPath bezierPathWithOvalInRect: NSMakeRect(560, 320, 140, 80)] fill];
	[[NSColor colorWithSRGBRed: 0.1 green: 0.5 blue: 0.2 alpha: 1] setStroke];
	NSBezierPath* line = [NSBezierPath bezierPath];
	line.lineWidth = 3;
	[line moveToPoint: NSMakePoint(20, 440)];
	[line curveToPoint: NSMakePoint(500, 440) controlPoint1: NSMakePoint(150, 380) controlPoint2: NSMakePoint(350, 500)];
	[line stroke];
}
@end

int main(int argc, char** argv)
{
	@autoreleasepool
	{
		NSApplication* application = [NSApplication sharedApplication];
		application.activationPolicy = NSApplicationActivationPolicyRegular;
		application.appearance = [NSAppearance appearanceNamed: NSAppearanceNameAqua];
		NSWindow* window = [[NSWindow alloc] initWithContentRect: NSMakeRect(300, 300, 780, 520) styleMask: NSWindowStyleMaskTitled | NSWindowStyleMaskClosable
			| NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable backing: NSBackingStoreBuffered defer: NO];
		window.title = @"Juicebox window";
		Patches* patches = [[Patches alloc] initWithFrame: NSMakeRect(0, 0, 780, 520)];
		window.contentView = patches;
		NSButton* button = [NSButton buttonWithTitle: @"Push Button" target: nil action: nil];
		button.frame = NSMakeRect(20, 30, 130, 32);
		NSButton* check = [NSButton checkboxWithTitle: @"Checkbox" target: nil action: nil];
		check.state = NSControlStateValueOn;
		check.frame = NSMakeRect(170, 34, 110, 24);
		NSSlider* slider = [NSSlider sliderWithValue: 0.3 minValue: 0 maxValue: 1 target: nil action: nil];
		slider.frame = NSMakeRect(300, 34, 180, 24);
		NSTextField* label = [NSTextField labelWithString: @"A label"];
		label.frame = NSMakeRect(20, 6, 200, 18);
		NSProgressIndicator* progress = [[NSProgressIndicator alloc] initWithFrame: NSMakeRect(20, 70, 300, 16)];
		progress.indeterminate = NO;
		progress.doubleValue = 60;
		for (NSView* view in @[ button, check, slider, label, progress ])
			[patches addSubview: view];
		[window makeKeyAndOrderFront: nil];
		[application activateIgnoringOtherApps: YES];
		if (argc > 1)
			[[NSString stringWithFormat: @"%ld\n", (long) window.windowNumber] writeToFile: @(argv[1]) atomically: YES encoding: NSUTF8StringEncoding error: nil];
		double seconds = argc > 2 ? atof(argv[2]) : 60;
		dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t) (seconds * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{ [application terminate: nil]; });
		[application run];
	}
	return 0;
}

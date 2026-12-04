// An app whose window is a Metal layer that presents a green frame twice a second, under a red UIKit bar on a blue
// background (a scene-based app, as the SDK requires): does the compositor show a layer whose frames another
// process draws with Metal? In a screenshot: red at the bar, green in the middle, blue above and below.
#import <UIKit/UIKit.h>
#import <Metal/Metal.h>
#import <QuartzCore/CAMetalLayer.h>
@interface MetalView : UIView
@end
@implementation MetalView
+ (Class)layerClass { return [CAMetalLayer class]; }
@end
@interface SceneDelegate : UIResponder <UIWindowSceneDelegate>
@property (strong, nonatomic) UIWindow* window;
@property (strong) id<MTLDevice> device;
@property (strong) id<MTLCommandQueue> queue;
@property (strong) MetalView* metal;
@property NSUInteger frames;
@end
@implementation SceneDelegate
- (void)scene:(UIScene*)scene willConnectToSession:(UISceneSession*)session options:(UISceneConnectionOptions*)options {
	UIWindowScene* windowScene = (UIWindowScene*) scene;
	self.window = [[UIWindow alloc] initWithWindowScene:windowScene];
	UIViewController* c = [UIViewController new];
	c.view.backgroundColor = UIColor.blueColor;
	CGRect bounds = windowScene.coordinateSpace.bounds;
	self.metal = [[MetalView alloc] initWithFrame:CGRectInset(bounds, 0, 200)];
	[c.view addSubview:self.metal];
	UIView* bar = [[UIView alloc] initWithFrame:CGRectMake(0, 120, bounds.size.width, 60)];
	bar.backgroundColor = UIColor.redColor;
	[c.view addSubview:bar];
	self.window.rootViewController = c;
	[self.window makeKeyAndVisible];
	self.device = MTLCreateSystemDefaultDevice();
	self.queue = [self.device newCommandQueue];
	CAMetalLayer* layer = (CAMetalLayer*) self.metal.layer;
	CGFloat scale = windowScene.screen.scale;
	layer.device = self.device; layer.pixelFormat = MTLPixelFormatBGRA8Unorm; layer.framebufferOnly = YES;
	layer.drawableSize = CGSizeMake(self.metal.bounds.size.width * scale, self.metal.bounds.size.height * scale);
	[NSTimer scheduledTimerWithTimeInterval:0.5 repeats:YES block:^(NSTimer* t) { [self draw]; }];
}
- (void)draw {
	CAMetalLayer* layer = (CAMetalLayer*) self.metal.layer;
	id<CAMetalDrawable> drawable = [layer nextDrawable];
	if (!drawable) { NSLog(@"metallayer: no drawable"); return; }
	MTLRenderPassDescriptor* p = [MTLRenderPassDescriptor renderPassDescriptor];
	p.colorAttachments[0].texture = drawable.texture; p.colorAttachments[0].loadAction = MTLLoadActionClear;
	p.colorAttachments[0].clearColor = MTLClearColorMake(0, 1, 0, 1); p.colorAttachments[0].storeAction = MTLStoreActionStore;
	id<MTLCommandBuffer> b = [self.queue commandBuffer];
	[[b renderCommandEncoderWithDescriptor:p] endEncoding];
	[b presentDrawable:drawable];
	[b commit];
	if (++self.frames % 10 == 1) NSLog(@"metallayer: presented frame %lu", (unsigned long) self.frames);
}
@end
@interface AppDelegate : UIResponder <UIApplicationDelegate>
@end
@implementation AppDelegate
- (UISceneConfiguration*)application:(UIApplication*)application configurationForConnectingSceneSession:(UISceneSession*)session options:(UISceneConnectionOptions*)options {
	UISceneConfiguration* c = [[UISceneConfiguration alloc] initWithName:@"Default" sessionRole:session.role];
	c.delegateClass = [SceneDelegate class];
	return c;
}
@end
int main(int argc, char** argv) { @autoreleasepool { return UIApplicationMain(argc, argv, nil, NSStringFromClass([AppDelegate class])); } }

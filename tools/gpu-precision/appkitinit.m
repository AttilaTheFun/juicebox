// appkitinit: interposed (DYLD_INSERT_LIBRARIES): sets AppKit up in the process before it runs, as a Mac's actool
// helper ends up doing (NSApplication, the application appearance), to test whether the icon's rendering path
// depends on it. $APPKITINIT: "app" (NSApplication only), "appearance" (also the drawing appearance), "all".
#import <AppKit/AppKit.h>
__attribute__((constructor)) static void appkitinit(void) {
    const char *m = getenv("APPKITINIT");
    if (!m) return;
    @autoreleasepool {
        [NSApplication sharedApplication];
        if (strcmp(m, "app")) {
            NSAppearance *a = NSApp.effectiveAppearance;
            [NSAppearance setCurrentAppearance:a];
            (void)NSAppearance.currentDrawingAppearance;
            if (!strcmp(m, "all")) [NSApp finishLaunching];
        }
    }
}

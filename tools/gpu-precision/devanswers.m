// devanswers: the default Metal device's answers to its argument-less selectors named on stdin (one per line), as
// "selector value", so a Mac's device and juicebox's can be diffed. Only reads; calls nothing that takes arguments.
//
//   clang -fobjc-arc devanswers.m -framework Metal -framework Foundation -o devanswers && ./devanswers < selectors.txt
#import <Metal/Metal.h>
#import <objc/runtime.h>
int main(void) {
    @autoreleasepool {
        id<MTLDevice> d = MTLCreateSystemDefaultDevice();
        char line[512];
        while (fgets(line, sizeof line, stdin)) {
            line[strcspn(line, "\r\n")] = 0;
            if (!*line || strchr(line, ':')) continue;
            SEL s = sel_registerName(line);
            if (![(id)d respondsToSelector:s]) { printf("%s (no)\n", line); continue; }
            NSMethodSignature *sig = [(id)d methodSignatureForSelector:s];
            const char *t = sig.methodReturnType;
            NSInvocation *inv = [NSInvocation invocationWithMethodSignature:sig];
            inv.selector = s;
            if (strncmp(line, "new", 3) == 0 || strncmp(line, "copy", 4) == 0 || strcmp(line, "init") == 0 || strcmp(line, "dealloc") == 0) continue;
            switch (t[0]) {
                case 'c': case 'B': { [inv invokeWithTarget:d]; char v = 0; [inv getReturnValue:&v]; printf("%s %d\n", line, v); break; }
                case 'i': case 'I': case 's': case 'S': { [inv invokeWithTarget:d]; int v = 0; [inv getReturnValue:&v]; printf("%s %d\n", line, v); break; }
                case 'q': case 'Q': case 'l': case 'L': { [inv invokeWithTarget:d]; long long v = 0; [inv getReturnValue:&v]; printf("%s %lld\n", line, v); break; }
                case 'f': { [inv invokeWithTarget:d]; float v = 0; [inv getReturnValue:&v]; printf("%s %g\n", line, v); break; }
                case 'd': { [inv invokeWithTarget:d]; double v = 0; [inv getReturnValue:&v]; printf("%s %g\n", line, v); break; }
                case '@': {
                    [inv invokeWithTarget:d]; void *v = NULL; [inv getReturnValue:&v];
                    id o = (__bridge id)v;
                    NSString *desc = [[o description] stringByReplacingOccurrencesOfString:@"\n" withString:@" "];
                    printf("%s %s\n", line, desc.length > 300 ? [[desc substringToIndex:300] UTF8String] : desc.UTF8String);
                    break;
                }
                default: printf("%s (type %s)\n", line, t); break;
            }
        }
    }
    return 0;
}

// cgdump: interposed (DYLD_INSERT_LIBRARIES) into actool's ibtoold: saves each image of 120 px or more that
// CGImageCreate makes or CGContextDrawImage draws (with its size, bitmap info, color space and the context's), to
// $SURFDUMP_DIR. Public Core Graphics API only.
#include <CoreGraphics/CoreGraphics.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <stdatomic.h>
static atomic_int counter;
static void name(char *buf, size_t n, CGColorSpaceRef cs) {
    CFStringRef s = cs ? CGColorSpaceCopyName(cs) : NULL;
    buf[0] = 0;
    if (s) { CFStringGetCString(s, buf, n, kCFStringEncodingUTF8); CFRelease(s); }
    for (char *c = buf; *c; c++) if (*c == '/' || *c == ' ') *c = '_';
}
static CGImageRef my_create(size_t w, size_t h, size_t bpc, size_t bpp, size_t bpr, CGColorSpaceRef cs, CGBitmapInfo info,
                            CGDataProviderRef p, const CGFloat *decode, bool interp, CGColorRenderingIntent intent) {
    CGImageRef r = CGImageCreate(w, h, bpc, bpp, bpr, cs, info, p, decode, interp, intent);
    const char *dir = getenv("SURFDUMP_DIR");
    if (dir && w >= 120) {
        char cn[256]; name(cn, sizeof cn, cs);
        char path[1024];
        snprintf(path, sizeof path, "%s/%d-%04d-img-%zux%zu-bpc%zu-bpp%zu-r%zu-i%x-%s.raw", dir, getpid(), atomic_fetch_add(&counter, 1), w, h, bpc, bpp, bpr, (unsigned)info, cn);
        CFDataRef d = CGDataProviderCopyData(p);
        FILE *f = fopen(path, "wb");
        if (f && d) fwrite(CFDataGetBytePtr(d), 1, CFDataGetLength(d), f);
        if (f) fclose(f);
        if (d) CFRelease(d);
    }
    return r;
}
static CGContextRef my_ctx(void *data, size_t w, size_t h, size_t bpc, size_t bpr, CGColorSpaceRef cs, uint32_t info) {
    CGContextRef r = CGBitmapContextCreate(data, w, h, bpc, bpr, cs, info);
    const char *dir = getenv("SURFDUMP_DIR");
    if (dir && w >= 120) {
        char cn[256]; name(cn, sizeof cn, cs);
        char path[1024];
        snprintf(path, sizeof path, "%s/%d-%04d-ctx-%zux%zu-bpc%zu-r%zu-i%x-%s", dir, getpid(), atomic_fetch_add(&counter, 1), w, h, bpc, bpr, (unsigned)info, cn);
        FILE *f = fopen(path, "w"); if (f) fclose(f);
    }
    return r;
}
static void my_draw(CGContextRef c, CGRect rect, CGImageRef img) {
    const char *dir = getenv("SURFDUMP_DIR");
    size_t w = CGImageGetWidth(img), h = CGImageGetHeight(img);
    if (dir && w >= 120) {
        char cn[256]; name(cn, sizeof cn, CGImageGetColorSpace(img));
        char path[1024];
        snprintf(path, sizeof path, "%s/%d-%04d-draw-%zux%zu-bpc%zu-bpp%zu-r%zu-i%x-%s-into-%zux%zu-rect%gx%g@%g,%g-q%d.raw", dir, getpid(), atomic_fetch_add(&counter, 1),
                 w, h, CGImageGetBitsPerComponent(img), CGImageGetBitsPerPixel(img), CGImageGetBytesPerRow(img), (unsigned)CGImageGetBitmapInfo(img), cn,
                 CGBitmapContextGetWidth(c), CGBitmapContextGetHeight(c), rect.size.width, rect.size.height, rect.origin.x, rect.origin.y, (int)CGContextGetInterpolationQuality(c));
        CFDataRef d = CGDataProviderCopyData(CGImageGetDataProvider(img));
        FILE *f = fopen(path, "wb");
        if (f && d) fwrite(CFDataGetBytePtr(d), 1, CFDataGetLength(d), f);
        if (f) fclose(f);
        if (d) CFRelease(d);
    }
    CGContextDrawImage(c, rect, img);
}
__attribute__((used)) static struct { const void *n, *o; } interposers[] __attribute__((section("__DATA,__interpose"))) = {
    { (const void *)my_create, (const void *)CGImageCreate },
    { (const void *)my_ctx, (const void *)CGBitmapContextCreate },
    { (const void *)my_draw, (const void *)CGContextDrawImage },
};

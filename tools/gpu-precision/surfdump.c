// Interposes IOSurfaceLock: after each lock of a 1024-wide surface, saves its bytes to $SURFDUMP_DIR/<pid>-<n>-<w>x<h>-<fourcc>-r<rowbytes>.raw
#include <IOSurface/IOSurface.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <stdatomic.h>
static atomic_int counter;
static kern_return_t my_lock(IOSurfaceRef s, IOSurfaceLockOptions o, uint32_t *seed) {
    kern_return_t r = IOSurfaceLock(s, o, seed);
    const char *dir = getenv("SURFDUMP_DIR");
    size_t w = IOSurfaceGetWidth(s), h = IOSurfaceGetHeight(s);
    if (r == 0 && dir && w >= 120) {
        OSType f = IOSurfaceGetPixelFormat(s);
        size_t rb = IOSurfaceGetBytesPerRow(s);
        char p[1024];
        snprintf(p, sizeof p, "%s/%d-%04d-%zux%zu-%c%c%c%c-r%zu-o%u.raw", dir, getpid(), atomic_fetch_add(&counter, 1), w, h,
                 (char)(f >> 24), (char)(f >> 16), (char)(f >> 8), (char)f, rb, (unsigned)o);
        FILE *fp = fopen(p, "wb");
        if (fp) { fwrite(IOSurfaceGetBaseAddress(s), 1, rb * h, fp); fclose(fp); }
    }
    return r;
}
__attribute__((used)) static struct { const void *n, *o; } interposers[] __attribute__((section("__DATA,__interpose"))) = {
    { (const void *)my_lock, (const void *)IOSurfaceLock },
};

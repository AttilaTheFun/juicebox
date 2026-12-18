// hostlike: interposed (DYLD_INSERT_LIBRARIES): sysctl, sysctlbyname and getpagesize answer as a Nimbus macOS VM
// (xcode_27_2) does, for the names $HOSTLIKE lists (comma-separated; "all" for every one below), to find which of the
// host's answers a framework chooses its path by. An experiment only.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/sysctl.h>
static int wanted(const char *name) {
    const char *w = getenv("HOSTLIKE");
    if (!w) return 0;
    if (!strcmp(w, "all")) return 1;
    size_t n = strlen(name);
    for (const char *p = w; (p = strstr(p, name)); p += n)
        if ((p == w || p[-1] == ',') && (p[n] == 0 || p[n] == ',')) return 1;
    return 0;
}
static int answer(const char *name, void *old, size_t *oldlen) {
    long long v; const char *s = NULL; int is64 = 0;
    if (!strcmp(name, "hw.ncpu") || !strcmp(name, "hw.physicalcpu") || !strcmp(name, "hw.logicalcpu") ||
        !strcmp(name, "hw.physicalcpu_max") || !strcmp(name, "hw.logicalcpu_max") || !strcmp(name, "hw.activecpu") ||
        !strcmp(name, "hw.perflevel0.physicalcpu") || !strcmp(name, "hw.perflevel0.logicalcpu")) v = 6;
    else if (!strcmp(name, "hw.memsize")) { v = 17179869184LL; is64 = 1; }
    else if (!strcmp(name, "hw.memsize_usable")) { v = 17168564224LL; is64 = 1; }
    else if (!strcmp(name, "hw.pagesize") || !strcmp(name, "vm.pagesize")) { v = 16384; is64 = !strcmp(name, "hw.pagesize"); }
    else if (!strcmp(name, "hw.l2cachesize")) { v = 8388608; is64 = 1; }
    else if (!strcmp(name, "machdep.cpu.brand_string")) s = "Apple M5 Ultra (Virtual)";
    else return -1;
    if (!wanted(name)) return -1;
    if (s) {
        size_t n = strlen(s) + 1;
        if (old) { if (*oldlen < n) return -1; memcpy(old, s, n); }
        *oldlen = n;
        return 0;
    }
    // the caller's buffer size decides 4 or 8 bytes, as the kernel's own answers do for most of these
    if (old && *oldlen >= 8 && is64) { *(long long *)old = v; *oldlen = 8; }
    else if (old && *oldlen >= 4) { *(int *)old = (int)v; *oldlen = 4; }
    else *oldlen = is64 ? 8 : 4;
    return 0;
}
static int my_sysctlbyname(const char *name, void *old, size_t *oldlen, void *new, size_t newlen) {
    if (!new && oldlen && answer(name, old, oldlen) == 0) return 0;
    return sysctlbyname(name, old, oldlen, new, newlen);
}
static int my_sysctl(int *mib, u_int n, void *old, size_t *oldlen, void *new, size_t newlen) {
    if (!new && oldlen && n == 2 && mib[0] == CTL_HW) {
        const char *name = mib[1] == HW_NCPU ? "hw.ncpu" : mib[1] == HW_MEMSIZE ? "hw.memsize" : mib[1] == HW_PAGESIZE ? "hw.pagesize" :
                           mib[1] == HW_AVAILCPU ? "hw.activecpu" : NULL;
        if (name && answer(name, old, oldlen) == 0) return 0;
    }
    return sysctl(mib, n, old, oldlen, new, newlen);
}
static int my_getpagesize(void) { return wanted("hw.pagesize") ? 16384 : getpagesize(); }
__attribute__((used)) static struct { const void *n, *o; } interposers[] __attribute__((section("__DATA,__interpose"))) = {
    { (const void *)my_sysctlbyname, (const void *)sysctlbyname },
    { (const void *)my_sysctl, (const void *)sysctl },
    { (const void *)my_getpagesize, (const void *)getpagesize },
};

// The quarantine questions left: run as a program without a flag, or as a sandboxed one ("boxed")
#include <sys/time.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/xattr.h>
#include <unistd.h>
extern void *_qtn_proc_alloc(void); extern int _qtn_proc_set_flags(void *, unsigned), _qtn_proc_apply_to_self(void *), _qtn_proc_init_with_self(void *); extern unsigned _qtn_proc_get_flags(void *); extern int _qtn_proc_set_identifier(void *, const char *);
static const char *q = "com.apple.quarantine";
static void flag(const char *what, const char *p) { char b[256]; ssize_t n = getxattr(p, q, b, sizeof b - 1, 0, XATTR_NOFOLLOW); if (n < 0) { printf("  %s: %s\n", what, errno == ENOATTR ? "no flag" : strerror(errno)); return; } b[n] = 0; char *t = strchr(b, ';'), *by = t ? strchr(t + 1, ';') : 0; printf("  %s: %.*s by %s\n", what, t ? (int)(t - b) : 99, b, by ? by + 1 : "?"); }
static void make(const char *p, const char *with) { int f = open(p, O_CREAT | O_RDWR | O_TRUNC, 0644); write(f, "old", 3); close(f); if (with && setxattr(p, q, with, strlen(with), 0, 0)) printf("  (no flag set on %s: %s)\n", p, strerror(errno)); }
static void set(unsigned f) { void *p = _qtn_proc_alloc(); int a = _qtn_proc_set_flags(p, f); _qtn_proc_set_identifier(p, "me"); int b = _qtn_proc_apply_to_self(p); void *r = _qtn_proc_alloc(); int c = _qtn_proc_init_with_self(r); printf("  asks for %x: %d %d; now %d %x\n", f, a, b, c, c ? 0 : _qtn_proc_get_flags(r)); }
int main(int n, char **a)
{
	setvbuf(stdout, 0, _IONBF, 0); char c[16]; int f;
	if (n > 1 && !strcmp(a[1], "lib")) { void *l = dlopen(a[2], RTLD_NOW); printf("  dlopen: %s\n", l ? "ok" : "refused"); if (!l) printf("    %.300s\n", dlerror()); return 0; }
	if (n > 1 && !strcmp(a[1], "twice")) { set(1); set(2); set(1); set(0); set(4); make("tw", 0); flag("a new file then", "tw"); return 0; }
	if (chdir(a[2])) perror("chdir");
	for (int i = 0; i < 3; i++) { const char *was = (const char *[]){ 0, "0083;65000000;Safari;", "00c3;65000000;Safari;ABCD" }[i]; char p[64]; printf(" a file with %s\n", was ? was : "no flag");
#define T(name, ...) do { snprintf(p, sizeof p, "%s/%d-%s", a[3], i, name); __VA_ARGS__; flag(name, p); } while (0)
		T("read", f = open(p, O_RDONLY); read(f, c, 1); close(f)); T("opened-to-write", f = open(p, O_WRONLY); close(f)); T("written", f = open(p, O_WRONLY); write(f, "x", 1); close(f)); T("truncate-by-path", if (truncate(p, 1)) perror("  truncate"));
		T("ftruncate", f = open(p, O_RDWR); ftruncate(f, 1); close(f)); T("chmod", chmod(p, 0600)); T("chmod-same", chmod(p, 0644)); T("utimes", utimes(p, 0)); T("setxattr", setxattr(p, "dev.juicebox.x", "y", 1, 0, 0)); T("chflags", chflags(p, UF_HIDDEN)); T("flock", f = open(p, O_RDONLY | O_EXLOCK); close(f));
		T("renamed", char w[80]; snprintf(w, sizeof w, "%s-new", p); rename(p, w); strcpy(p, w)); T("linked", char w[80]; snprintf(w, sizeof w, "%s-ln", p); link(p, w)); T("mapped", f = open(p, O_RDWR); void *m = mmap(0, 3, 3, MAP_SHARED, f, 0); if (m != MAP_FAILED) *(char *)m = 'z'; close(f)); }
	printf(" new things\n"); struct sockaddr_un s = { .sun_family = AF_UNIX }; f = socket(AF_UNIX, SOCK_STREAM, 0); snprintf(s.sun_path, sizeof s.sun_path, "sock"); unlink("sock"); if (bind(f, (void *)&s, sizeof s)) perror("  bind"); flag("a socket", "sock"); mkdir("dir", 0755); flag("a folder", "dir"); f = open("dir/in", O_CREAT | O_WRONLY, 0644); close(f); flag("a file in it", "dir/in"); f = open("ro", O_CREAT | O_RDONLY, 0644); close(f); flag("created, opened to read", "ro");
	system("/usr/bin/touch t1; /bin/cp t1 t2; echo x > t3"); flag("touch", "t1"); flag("cp", "t2"); flag("a shell's >", "t3");
	return 0;
}

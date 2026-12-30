// The first start of a downloaded app: macOS runs it from a read-only view (nullfs, "translocation"). This is the app, which
// writes down where it is and what it can do there; with a word before, the tool that looks from outside. Paths are given without
// what differs each time. usage: <app> <file to write>; tool mounts|mount <folder>|unmount <path> [force]|path <app's name>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <mach-o/dyld.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/param.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <sys/xattr.h>
#include <unistd.h>
static FILE *out;
static const char *said(long r) { return r < 0 ? strerror(errno) : "ok"; }
static const char *named(const char *p) { // /private/var/folders/<..>/T/AppTranslocation/<UUID>/... without its two parts, and the test's own folder
	static char made[4][2048]; static int n; char *o = made[n++ % 4]; const char *t = strstr(p, "/T/AppTranslocation/"), *w = getenv("FIRST_WORK");
	if (!w) { static char given[1024]; FILE *f = fopen("/tmp/quarantine-first.work", "r"); if (f) { fgets(given, sizeof given, f); fclose(f); given[strcspn(given, "\n")] = 0; w = given; } }
	if (t && strncmp(p, "/private/var/folders/", 21) == 0) { const char *u = t + 20; snprintf(o, 2048, "<view%s>%s", strcspn(u, "/") == 36 ? "" : "?", u + strcspn(u, "/")); }
	else if (w && *w && strncmp(p, w, strlen(w)) == 0) snprintf(o, 2048, "<work>%s", p + strlen(w)); else snprintf(o, 2048, "%s", p); return o; }
static void about(const char *what, const char *p) { struct statfs s; struct stat t; char v[300]; if (statfs(p, &s) || stat(p, &t)) { fprintf(out, "  %s: %s\n", what, strerror(errno)); return; }
	long n = getxattr(p, "com.apple.quarantine", v, 299, 0, 0); v[n < 0 ? 0 : n] = 0;
	if (strcmp(s.f_fstypename, "nullfs")) fprintf(out, "  %s: %s, in no view", what, named(p)); else fprintf(out, "  %s: %s, %s from %s on %s, flags %x, user %d's", what, named(p), s.f_fstypename, named(s.f_mntfromname), named(s.f_mntonname), s.f_flags, s.f_owner == getuid() ? 1 : 0);
	fprintf(out, "; owner %s, mode %o, quarantine %.4s\n", t.st_uid == getuid() ? "the user" : "another", t.st_mode, n < 0 ? "none" : v); }
static void in(const char *view) { char p[1200], q[1200]; int f;
	#define TRY(what, call) do { errno = 0; long r = call; fprintf(out, "  %s: %s\n", what, said(r)); } while (0)
	snprintf(p, 1200, "%s/d/x", view); TRY("a new file beside the app", open(p, O_CREAT | O_WRONLY, 0644)); TRY("a new folder beside it", mkdir(p, 0755)); snprintf(p, 1200, "%s/x", view); TRY("a new file in the view's folder", open(p, O_CREAT | O_WRONLY, 0644)); }
int main(int n, char **a) { out = stdout; char p[1200], q[1200], own[1200]; unsigned size = sizeof own; _NSGetExecutablePath(own, &size);
	if (n > 1 && !strcmp(a[1], "mounts")) { struct statfs *s; int c = getmntinfo(&s, MNT_NOWAIT), k = 0; for (int i = 0; i < c; i++) if (!strcmp(s[i].f_fstypename, "nullfs") && strstr(s[i].f_mntfromname, "/quarantine-first.")) { k++; printf("  %s on %s, flags %x\n", named(s[i].f_mntfromname), named(s[i].f_mntonname), s[i].f_flags); } printf("  %d of them\n", k); return 0; }
	if (n > 2 && !strcmp(a[1], "path")) { struct statfs *s; int c = getmntinfo(&s, MNT_NOWAIT); for (int i = 0; i < c; i++) if (!strcmp(s[i].f_fstypename, "nullfs") && strstr(s[i].f_mntfromname, a[2])) puts(s[i].f_mntonname); return 0; }
	if (n > 2 && !strcmp(a[1], "mount")) { struct { unsigned long long flags; char path[1024]; } d = {0}; strcpy(d.path, a[3]); int f = open(a[2], O_RDONLY | O_DIRECTORY); int r = fmount("nullfs", f, MNT_RDONLY, &d); printf("  %s\n", said(r)); return 0; }
	if (n > 2 && !strcmp(a[1], "unmount")) { int r = unmount(a[2], n > 3 ? MNT_FORCE : 0); printf("  %s\n", said(r)); return 0; }
	if (n < 2) return 0;
	snprintf(p, 1200, "%s.new", a[1]); out = fopen(p, "w"); if (!out) return 1; about("the program", own); char *c = strstr(own, "/Contents/"); if (c) *c = 0; about("the app", own);
	int f; char real[1200] = ""; snprintf(q, 1200, "%s/Contents/Info.plist", own); f = open(q, O_RDONLY); if (f >= 0) fcntl(f, F_GETPATH, real); fprintf(out, "  a file of it, by its descriptor: %s\n", named(real)); real[0] = 0; realpath(q, real); fprintf(out, "  ... and its real path: %s\n", named(real));
	if (strstr(own, "/AppTranslocation/")) {
		TRY("writing to a file of it", open(q, O_WRONLY)); TRY("removing it", unlink(q)); TRY("its mode", chmod(q, 0600)); TRY("an attribute", setxattr(q, "x", "y", 1, 0, 0)); TRY("taking the flag off", removexattr(own, "com.apple.quarantine", 0)); snprintf(p, 1200, "%s/Contents/x", own); TRY("a new file in it", open(p, O_CREAT | O_WRONLY, 0644)); TRY("a file of it renamed", rename(q, p));
		char *l = strrchr(own, '/'); *l = 0; about("the folder it is in", own); l = strrchr(own, '/'); *l = 0; about("the view", own);
		DIR *d = opendir(own); struct dirent *e; int k = 0; char names[256] = ""; while (d && (e = readdir(d))) { k++; if (e->d_name[0] != '.') strlcat(names, e->d_name, 256); } fprintf(out, "  what is in the view: %d names, %s\n", k, names); in(own); }
	fprintf(out, "  its other program: "); fflush(out); snprintf(q, 1200, "%s", a[0]); _NSGetExecutablePath(q, (size = 1200, &size)); c = strrchr(q, '/'); strcpy(c, "/Other"); pid_t pid = fork(); if (!pid) { execl(q, q, NULL); _exit(9); } int s; waitpid(pid, &s, 0); fprintf(out, "%d\n", s); fclose(out);
	snprintf(p, 1200, "%s.new", a[1]); rename(p, a[1]); for (int i = 0; i < 300; i++) { snprintf(p, 1200, "%s.end", a[1]); if (!access(p, F_OK)) break; usleep(100000); } return 0; }

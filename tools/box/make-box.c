// make-box <a container's process> <name> <the boxes' folder> <a system folder>...: makes a box in that container, for the
// folder <name> in the boxes' folder, with the system folders in it to read, and answers with the number of the box's first
// process. A system folder with a + before it is shown with the box's owners: root's files as the box's root's (docs/box.md).
//
// It runs with full rights OUTSIDE the container, never in it. Nothing the box or the container's root can change is run or
// trusted here, and nothing is asked for later: both /procs are made, covered and locked before a process of the box can
// look at them. juicebox' CI makes its test boxes with it; an engine that offers boxes has a program of its own.
#define _GNU_SOURCE
#include <sys/sysmacros.h>
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/mount.h>
#include <linux/openat2.h>
#include <net/if.h>
#include <sched.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <grp.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>
#ifndef MS_REMOUNT
#define MS_RDONLY 1
#define MS_NOSUID 2
#define MS_NODEV 4
#define MS_NOEXEC 8
#define MS_REMOUNT 32
#define MS_BIND 4096
#define MS_REC 16384
#define MS_PRIVATE (1 << 18)
#endif
int mount(const char *, const char *, const char *, unsigned long, const void *);
int umount2(const char *, int);
#define MNT_DETACH 2
static int procfd, slashfd, lockfd;   // the starter's own /proc; the container's root folder
static void die(const char *f, ...) { int e = errno; va_list a; va_start(a, f); fprintf(stderr, "make-box: "); vfprintf(stderr, f, a); fprintf(stderr, ": %s\n", strerror(e)); exit(1); }
#define must(x, ...) ({ __typeof__(x) r_ = (x); if ((long) r_ < 0) die(__VA_ARGS__); r_; })
// a path of the container, no link followed anywhere in it
static int inside(const char *path, int flags) {
	struct open_how how = { .flags = flags | O_CLOEXEC, .resolve = RESOLVE_IN_ROOT | RESOLVE_NO_SYMLINKS | RESOLVE_NO_MAGICLINKS };
	return syscall(SYS_openat2, slashfd, path, &how, sizeof how);
}
#define USERS "0 501 1\n1 1 500\n501 0 1\n502 502 4294966793\n"   // the box's users, by the container's numbers
#define GROUPS "0 20 1\n1 1 19\n20 0 1\n21 21 4294967274\n"
static void put(int at, const char *path, const char *text) { int fd = must(openat(at, path, O_WRONLY | O_CLOEXEC), "%s", path); must(write(fd, text, strlen(text)), "write %s", path); close(fd); }
// A user namespace with the box's users, for mounts that show files with the box's owners. (Not the box's own, which there
// isn't yet; a process that waits holds it until it is open here.)
static int owners(void) {
	int ready[2], done[2]; must(pipe2(ready, O_CLOEXEC), "pipe"); must(pipe2(done, O_CLOEXEC), "pipe");
	pid_t p = must(fork(), "fork"); char c, path[64];
	if (!p) { close(ready[0]); close(done[1]); must(unshare(CLONE_NEWUSER), "unshare user"); must(write(ready[1], "", 1), "ready"); read(done[0], &c, 1); _exit(0); }
	close(ready[1]); if (read(ready[0], &c, 1) != 1) { errno = EPERM; die("the owners"); }
	snprintf(path, sizeof path, "%d/uid_map", p); put(procfd, path, USERS); snprintf(path, sizeof path, "%d/gid_map", p); put(procfd, path, GROUPS);
	snprintf(path, sizeof path, "%d/ns/user", p); int fd = must(openat(procfd, path, O_RDONLY | O_CLOEXEC), "%s", path);
	close(done[1]); waitpid(p, NULL, 0); close(ready[0]); close(done[0]); return fd;
}
static void graft(const char *from, const char *to, int readonly, int isfile, int users) {
	int fd = inside(from, O_PATH);
	if (fd < 0) die("%s (a link, or not there)", from);
	struct stat st; must(fstat(fd, &st), "stat %s", from);
	if (isfile ? !S_ISCHR(st.st_mode) : !S_ISDIR(st.st_mode)) { errno = EINVAL; die("%s isn't what it should be", from); }
	int tree = must(syscall(SYS_open_tree, fd, "", AT_EMPTY_PATH | OPEN_TREE_CLONE | OPEN_TREE_CLOEXEC | (isfile || users >= 0 ? 0 : AT_RECURSIVE)), "open_tree %s", from);
	struct mount_attr attr = { .attr_set = (readonly ? MOUNT_ATTR_RDONLY : 0) | MOUNT_ATTR_NOSUID | (isfile ? 0 : MOUNT_ATTR_NODEV), .propagation = MS_PRIVATE };
	if (users >= 0) { attr.attr_set |= MOUNT_ATTR_IDMAP; attr.userns_fd = users; }
	must(syscall(SYS_mount_setattr, tree, "", AT_EMPTY_PATH | AT_RECURSIVE, &attr, sizeof attr), "mount_setattr %s", from);
	must(syscall(SYS_move_mount, tree, "", AT_FDCWD, to, MOVE_MOUNT_F_EMPTY_PATH), "move_mount %s", to);
	close(tree); close(fd);
}
// an absolute path without a step to . or ..
static int plain(const char *p) {
	if (p[0] != '/' || strlen(p) > 150) return 0;
	for (const char *s = p; (s = strstr(s, "/.")); s++) if (!s[2] || s[2] == '/' || (s[2] == '.' && (!s[3] || s[3] == '/'))) return 0;
	return 1;
}
static void dir(const char *p) { char b[512]; snprintf(b, sizeof b, "%s", p); for (char *s = b + 1; *s; s++) if (*s == '/') { *s = 0; mkdir(b, 0755); *s = '/'; } if (mkdir(b, 0755) && errno != EEXIST) die("mkdir %s", p); }
#define N "/tmp"  // where the tree is built, in a mount namespace no one else is in
// What is hidden of a /proc: what tells about the machine or steers it, and what only root may read (tester in the box is the
// container's root outside). sys is only to read. The rest is known to be harmless.
static const char *const hidden[] = { "kpagecgroup", "kpagecount", "kpageflags", "pagetypeinfo", "slabinfo", "vmallocinfo",
	"bus", "fs", "irq", "keys", "timer_list", "kcore", "sysrq-trigger", "acpi", "scsi", 0 };
static void proc(const char *at) {
	must(mount("proc", at, "proc", MS_NOSUID | MS_NODEV | MS_NOEXEC, NULL), "mount %s", at);
	char p[600]; snprintf(p, sizeof p, "%s/sys/kernel/pid_max", at); put(AT_FDCWD, p, "100000");   // (this namespace's own)
	DIR *d = opendir(at); struct dirent *e; if (!d) die("opendir %s", at);
	while ((e = readdir(d))) {
		if (e->d_name[0] == '.' || (e->d_name[0] >= '0' && e->d_name[0] <= '9')) continue;
		int hide = 0; for (int i = 0; hidden[i]; i++) if (!strcmp(hidden[i], e->d_name)) hide = 1;
		if (!hide) continue;
		snprintf(p, sizeof p, "%s/%s", at, e->d_name); struct stat st; must(lstat(p, &st), "stat %s", p);
		if (S_ISLNK(st.st_mode)) { errno = EINVAL; die("%s: a link I don't know", p); }
		must(mount(S_ISDIR(st.st_mode) ? N "/run/nothing/dir" : N "/run/nothing/file", p, NULL, MS_BIND, NULL), "cover %s", p);
	}
	closedir(d);
	snprintf(p, sizeof p, "%s/sys", at);
	must(mount(p, p, NULL, MS_BIND | MS_REC, NULL), "bind %s", p);
	must(mount(NULL, p, NULL, MS_REMOUNT | MS_BIND | MS_RDONLY | MS_NOSUID | MS_NODEV | MS_NOEXEC, NULL), "read-only %s", p);
}
static void in_pidns(pid_t of, const char *at) {   // proc(at), by a process of that process's PID namespace
	pid_t h = must(fork(), "fork");
	if (!h) {
		int fd = must(syscall(SYS_pidfd_open, of, 0), "pidfd"); must(setns(fd, CLONE_NEWPID), "setns pid");
		pid_t c = must(fork(), "fork"); if (!c) { proc(at); _exit(0); }
		int st; waitpid(c, &st, 0); _exit(st != 0);
	}
	int st; waitpid(h, &st, 0); if (st) exit(1);
}
static pid_t who(int s) {   // the process that said something on this socket, by this namespace's number
	char b; union { char c[CMSG_SPACE(sizeof(struct ucred))]; struct cmsghdr a; } u; struct iovec v = { &b, 1 };
	struct msghdr m = { .msg_iov = &v, .msg_iovlen = 1, .msg_control = u.c, .msg_controllen = sizeof u.c };
	if (recvmsg(s, &m, 0) != 1 || !CMSG_FIRSTHDR(&m)) die("no word from the box");
	struct ucred c; memcpy(&c, CMSG_DATA(CMSG_FIRSTHDR(&m)), sizeof c); return c.pid;
}
static int take(int s) {   // a descriptor sent over it
	char b; union { char c[CMSG_SPACE(sizeof(int))]; struct cmsghdr a; } u; struct iovec v = { &b, 1 };
	struct msghdr m = { .msg_iov = &v, .msg_iovlen = 1, .msg_control = u.c, .msg_controllen = sizeof u.c };
	if (recvmsg(s, &m, 0) != 1 || !CMSG_FIRSTHDR(&m)) _exit(1);
	int fd; memcpy(&fd, CMSG_DATA(CMSG_FIRSTHDR(&m)), sizeof fd); return fd;
}
static void give(int s, int fd) {
	char b = 0; union { char c[CMSG_SPACE(sizeof(int))]; struct cmsghdr a; } u; struct iovec v = { &b, 1 };
	struct msghdr m = { .msg_iov = &v, .msg_iovlen = 1, .msg_control = u.c, .msg_controllen = sizeof u.c };
	struct cmsghdr *c = CMSG_FIRSTHDR(&m); c->cmsg_level = SOL_SOCKET; c->cmsg_type = SCM_RIGHTS; c->cmsg_len = CMSG_LEN(sizeof fd); memcpy(CMSG_DATA(c), &fd, sizeof fd);
	must(sendmsg(s, &m, MSG_NOSIGNAL), "send");
}
// The box's second process, the first of a process namespace of its own whose /proc is made already. It waits until someone in
// the box writes a program and its arguments, each ended by a zero byte, into /run/box/start, and becomes that program. The
// starter itself names no program, and what runs here has the box's rights only.
static void second(void) {
	setsid(); char b[4096]; ssize_t n = 0, k; int f = must(open("/run/box/start", O_RDONLY | O_CLOEXEC), "start");
	while (n < (ssize_t) sizeof b && (k = read(f, b + n, sizeof b - n)) > 0) n += k;
	char *v[64]; int c = 0; if (n <= 0 || n == sizeof b || b[n - 1] || b[0] != '/') { fprintf(stderr, "second: no program\n"); _exit(1); }
	for (char *q = b; q < b + n && c < 63; q += strlen(q) + 1) v[c++] = q;
	v[c] = NULL; unlink("/run/box/start"); execv(v[0], v); fprintf(stderr, "second: %s: %s\n", v[0], strerror(errno)); _exit(127);
}
static void first(int *x, int *y, const char *name) {   // the box's first process (and, in its child, the second)
	must(unshare(CLONE_NEWPID), "unshare pid"); pid_t p = must(fork(), "fork");
	int s = p ? x[1] : y[1]; close(p ? y[1] : x[1]);
	must(send(s, "", 1, 0), "send");
	int m = take(s); must(setns(m, CLONE_NEWNS), "enter the box's mounts"); must(chdir("/"), "chdir"); close(m);
	int null = open("/dev/null", O_RDWR);
	if (!p) { close(lockfd); dup2(null, 0); int log = open("/run/box/second/log", O_CREAT | O_WRONLY | O_CLOEXEC, 0600); dup2(log, 1); dup2(log, 2); must(send(s, "", 1, 0), "send"); close(s); second(); }
	sethostname(name, strlen(name));
	struct ifreq r = { .ifr_name = "lo", .ifr_flags = IFF_UP | IFF_RUNNING }; int n = socket(AF_INET, SOCK_DGRAM, 0); ioctl(n, SIOCSIFFLAGS, &r); close(n);
	must(send(s, "", 1, 0), "send");
	// (the box lives from here only if the starter has said its number: were the starter gone, no one would know of it)
	char c0; if (recv(s, &c0, 1, 0) != 1) _exit(1);
	dup2(null, 0); dup2(null, 1); dup2(null, 2); setsid(); prctl(PR_SET_NAME, "box");
	// (until here the kernel let no one of the container look into this process or enter: it has changed its IDs and run no
	// program since. The box is complete now, and its owner may come in.)
	prctl(PR_SET_DUMPABLE, 1); send(s, "", 1, MSG_NOSIGNAL); close(s);
	// (it stays to reap what the box's processes leave behind; the box ends when it is killed)
	sigset_t c; sigemptyset(&c); sigaddset(&c, SIGCHLD); sigprocmask(SIG_BLOCK, &c, NULL);
	for (int sig;; sigwait(&c, &sig)) while (waitpid(-1, NULL, WNOHANG) > 0);
}
int main(int argc, char **argv) {
	// the whole form: a name of small letters, digits and hyphens
	if (argc < 4 || !argv[2][0] || strlen(argv[2]) > 40 || strspn(argv[2], "abcdefghijklmnopqrstuvwxyz0123456789-") != strlen(argv[2])) { fprintf(stderr, "make-box: a name of a-z, 0-9 and - only\n"); return 2; }
	// the rest is said by whoever runs the container, never by an agent: the folder of the boxes, the system's folders
	for (int i = 3; i < argc; i++) if (!plain(argv[i] + (i > 3 && argv[i][0] == '+'))) { fprintf(stderr, "make-box: %s: not a plain absolute path\n", argv[i]); return 2; }
	const char *name = argv[2], *boxes = argv[3]; char *const *system = argv + 4; char from[256], to[512]; pid_t of = atoi(argv[1]);
	procfd = must(open("/proc", O_PATH | O_DIRECTORY | O_CLOEXEC), "/proc");
	int container = must(syscall(SYS_pidfd_open, of, 0), "the container");
	must(setns(container, CLONE_NEWNS), "the container's mounts");
	must(unshare(CLONE_NEWNS), "unshare"); must(mount(NULL, "/", NULL, MS_REC | MS_PRIVATE, NULL), "private");
	slashfd = must(open("/", O_PATH | O_DIRECTORY | O_CLOEXEC), "/");
	umask(0); must(mount("tree", N, "tmpfs", MS_NOSUID | MS_NODEV, "mode=755,size=1m"), "tree");
	// the folder first: refused if it, or anything on the way to it, is a link
	snprintf(from, sizeof from, "%s/%s", boxes, name); snprintf(to, sizeof to, N "%s", from); dir(to); graft(from, to, 0, 0, -1);
	// one box at a time for a folder: the box's first process holds this lock for as long as it lives. (A file, not the
	// folder: from a descriptor of a folder outside the box, ".." would lead out of it.)
	snprintf(from, sizeof from, "%s/%s", boxes, name); int folder = must(inside(from, O_PATH | O_DIRECTORY), "folder");
	struct open_how how = { .flags = O_RDONLY | O_CREAT | O_NONBLOCK | O_CLOEXEC, .mode = 0600, .resolve = RESOLVE_BENEATH | RESOLVE_NO_SYMLINKS | RESOLVE_NO_XDEV };
	int lock = must(syscall(SYS_openat2, folder, "box.lock", &how, sizeof how), "box.lock"); struct stat ls; close(folder);
	must(fstat(lock, &ls), "box.lock"); if (!S_ISREG(ls.st_mode)) { errno = EINVAL; die("box.lock"); }
	if (flock(lock, LOCK_EX | LOCK_NB)) die("this folder has a box already"); lockfd = lock;
	int users = -1;
	for (int i = 0; system[i]; i++) {
		int theirs = system[i][0] == '+'; const char *f = system[i] + theirs; if (theirs && users < 0) users = owners();
		snprintf(to, sizeof to, N "%s", f); dir(to); graft(f, to, 1, 0, theirs ? users : -1);
	}
	dir(N "/sys"); graft("/sys", N "/sys", 1, 0, -1);
	static const char *const links[][2] = { {"usr/bin", "bin"}, {"usr/sbin", "sbin"}, {"usr/lib", "lib"} };
	for (int i = 0; i < 3; i++) { snprintf(to, sizeof to, N "/%s", links[i][1]); must(symlink(links[i][0], to), "link %s", to); }
	dir(N "/run"); must(mount("run", N "/run", "tmpfs", MS_NOSUID | MS_NODEV, "mode=755,size=64m"), "run");
	dir(N "/run/nothing/dir"); close(must(open(N "/run/nothing/file", O_CREAT | O_WRONLY | O_CLOEXEC, 0444), "nothing"));
	must(mount("nothing", N "/run/nothing", "tmpfs", MS_NOSUID | MS_NODEV, "mode=755,size=4k"), "nothing");
	dir(N "/run/nothing/dir"); close(must(open(N "/run/nothing/file", O_CREAT | O_WRONLY | O_CLOEXEC, 0444), "nothing"));
	must(mount(NULL, N "/run/nothing", NULL, MS_REMOUNT | MS_RDONLY | MS_NOSUID | MS_NODEV, NULL), "nothing");
	dir(N "/run/box/second/proc"); must(mkfifo(N "/run/box/start", 0600), "start");
	dir(N "/dev"); must(mount("dev", N "/dev", "tmpfs", MS_NOSUID, "mode=755,size=1m"), "dev");
	// (made here, not bound from the container's: each would be one more mount, and the box itself can't make a device)
	static const struct { const char *name; int major, minor; } devices[] = { {"null", 1, 3}, {"zero", 1, 5}, {"full", 1, 7}, {"random", 1, 8}, {"urandom", 1, 9}, {"tty", 5, 0} };
	for (int i = 0; i < 6; i++) { snprintf(to, sizeof to, N "/dev/%s", devices[i].name); must(mknod(to, S_IFCHR | 0666, makedev(devices[i].major, devices[i].minor)), "%s", to); }
	dir(N "/dev/pts"); must(mount("devpts", N "/dev/pts", "devpts", MS_NOSUID | MS_NOEXEC, "newinstance,ptmxmode=0666,mode=620"), "devpts"); symlink("pts/ptmx", N "/dev/ptmx");
	dir(N "/dev/shm"); must(mount("shm", N "/dev/shm", "tmpfs", MS_NOSUID | MS_NODEV, "mode=1777"), "shm"); dir(N "/dev/mqueue");
	symlink("/proc/self/fd", N "/dev/fd"); symlink("/proc/self/fd/0", N "/dev/stdin"); symlink("/proc/self/fd/1", N "/dev/stdout"); symlink("/proc/self/fd/2", N "/dev/stderr");
	static const char *const own[][2] = { {"tmp", "1777"}, {"vartmp", "1777"}, {"varlib", "755"}, {"work", "777"} };
	static const char *const ownat[] = { "/tmp", "/var/tmp", "/var/lib", "/work" };
	for (int i = 0; i < 4; i++) {   // (folders of the box's own folder; bind() refuses links here too)
		snprintf(from, sizeof from, "%s/%s/%s", boxes, name, own[i][0]); int up = inside(from, O_PATH);
		if (up < 0) { char f[256]; snprintf(f, sizeof f, "%s/%s", boxes, name); int d = must(inside(f, O_PATH | O_DIRECTORY), "folder"); must(mkdirat(d, own[i][0], strtol(own[i][1], 0, 8)), "mkdir %s", from); close(d); } else close(up);
		snprintf(to, sizeof to, N "%s", ownat[i]); dir(to); graft(from, to, 0, 0, -1);
	}
	dir(N "/proc");
	// the box's processes: they wait in the container's PID namespace, with the container's rights and less
	int x[2], y[2], on = 1; must(socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, x), "pair"); must(socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, y), "pair");
	setsockopt(x[0], SOL_SOCKET, SO_PASSCRED, &on, sizeof on); setsockopt(y[0], SOL_SOCKET, SO_PASSCRED, &on, sizeof on);
	must(setns(container, CLONE_NEWPID), "the container's processes"); fflush(NULL);
	pid_t a = must(fork(), "fork");
	if (!a) {
		close(slashfd); close(procfd); close(container);
		close(x[0]); close(y[0]);   // (the starter's ends: with one held here, its death would never be noticed)
		// (in mounts of its own: none of what is made below ever appears where the box's owner could look)
		must(unshare(CLONE_NEWNS), "unshare"); must(chdir("/"), "chdir");
		must(unshare(CLONE_NEWUSER | CLONE_NEWIPC | CLONE_NEWUTS | CLONE_NEWNET | CLONE_NEWPID), "unshare");
		must(send(x[1], "", 1, 0), "send"); char c; if (recv(x[1], &c, 1, 0) != 1) _exit(1);   // (the starter is gone)
		if (setgroups(0, NULL) || setresgid(0, 0, 0) || setresuid(0, 0, 0)) die("ids");
		if (must(fork(), "fork") == 0) first(x, y, name);
		_exit(0);
	}
	close(x[1]); close(y[1]);
	who(x[0]); snprintf(to, sizeof to, "%d/uid_map", a); put(procfd, to, USERS);
	snprintf(to, sizeof to, "%d/gid_map", a); put(procfd, to, GROUPS);
	must(send(x[0], "", 1, 0), "send");
	pid_t px = who(x[0]), py = who(y[0]);
	// (the starter's own children go to the starter's PID namespace again)
	int mine = must(openat(procfd, "self/ns/pid", O_RDONLY | O_CLOEXEC), "own ns"); must(setns(mine, CLONE_NEWPID), "own processes");
	in_pidns(px, N "/proc"); in_pidns(py, N "/run/box/second/proc");
	must(umount2(N "/run/nothing", MNT_DETACH), "nothing");   // (the covers keep it alive; one mount less in the box)
	// only the tree is left; its top can't be written any more
	must(mount(NULL, N, NULL, MS_REMOUNT | MS_BIND | MS_RDONLY | MS_NOSUID | MS_NODEV, NULL), "tree"); must(mount(NULL, N "/dev", NULL, MS_REMOUNT | MS_BIND | MS_RDONLY | MS_NOSUID, NULL), "dev");
	must(chdir(N), "chdir"); must(syscall(SYS_pivot_root, ".", "."), "pivot"); must(umount2(".", MNT_DETACH), "old root"); must(chdir("/"), "chdir");
	// a copy of these mounts that belongs to the box: the kernel locks every one of them to its place and flags
	int go[2], back[2]; must(pipe2(go, O_CLOEXEC), "pipe"); must(pipe2(back, O_CLOEXEC), "pipe");
	pid_t b = must(fork(), "fork");
	if (!b) { char c; int u = must(syscall(SYS_pidfd_open, px, 0), "pidfd"); must(setns(u, CLONE_NEWUSER), "the box's users"); must(unshare(CLONE_NEWNS), "the box's mounts"); write(back[1], "", 1); close(go[1]); read(go[0], &c, 1); _exit(0); }
	char c; close(back[1]); if (read(back[0], &c, 1) != 1) die("the box's mounts");
	snprintf(to, sizeof to, "%d/ns/mnt", b); int m = must(openat(procfd, to, O_RDONLY | O_CLOEXEC), "%s", to);
	give(x[0], m); give(y[0], m); who(x[0]); who(y[0]); kill(b, SIGKILL); waitpid(b, NULL, 0); waitpid(a, NULL, 0);
	// its number in the container
	char st[4096]; snprintf(to, sizeof to, "%d/status", px); int f = must(openat(procfd, to, O_RDONLY | O_CLOEXEC), "%s", to); ssize_t n = read(f, st, sizeof st - 1); st[n > 0 ? n : 0] = 0;
	char *q = strstr(st, "NSpid:"); printf("%d %.*s\n", px, q ? (int) strcspn(q, "\n") : 0, q ? q : ""); if (fflush(stdout)) die("its number");
	must(send(x[0], "", 1, MSG_NOSIGNAL), "send"); who(x[0]);   // (only now does the box stay, whatever becomes of the starter)
	return 0;
}

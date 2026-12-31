// A sandboxed app with an XPC service that has no sandbox, putting a new version of another app in place: which files carry
// com.apple.quarantine after each step. updater.sh builds it, runs it and opens the result. Built twice:
//   -DAPP       the sandboxed app:  updater <way> <folder the script made>
//   -DHELPER    the service in its bundle
// The ways: noqtn (the helper unpacks with ditto --noqtn, takes every flag off, swaps the app in), plain (ditto as it is, swaps),
// self (the sandboxed app unpacks, the helper swaps), moved (the sandboxed app renames the folder that holds an app).
#import <Foundation/Foundation.h>
#include <dlfcn.h>
#include <errno.h>
#include <fts.h>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/stdio.h>
#include <sys/wait.h>
#include <sys/xattr.h>
#include <xpc/xpc.h>
#define NAME "com.apple.quarantine"
extern char **environ;
#define CALL(result, name, ...) ({ static result (*call_)(); if (!call_) call_ = dlsym(RTLD_DEFAULT, "_" #name); call_(__VA_ARGS__); })
static NSString *flag(NSString *path)
{
	char v[256] = { 0 }; ssize_t n = getxattr(path.fileSystemRepresentation, NAME, v, 255, 0, XATTR_NOFOLLOW);
	if (n < 0) return errno == ENOATTR ? @"no flag" : @(strerror(errno));
	NSArray *f = [@(v) componentsSeparatedByString:@";"]; return [NSString stringWithFormat:@"%@ by %@", f[0], f.count > 2 ? f[2] : @"-"];
}
// how many of the files and folders at and under a path carry which flag; `off`: takes them off
static NSString *under(NSString *path, BOOL off)
{
	NSCountedSet *found = [NSCountedSet set]; int failed = 0; char *at[] = { (char *) path.fileSystemRepresentation, NULL };
	FTS *t = fts_open(at, FTS_PHYSICAL | FTS_NOCHDIR, NULL); FTSENT *e;
	while (t && (e = fts_read(t))) {
		if (e->fts_info == FTS_DP) continue;
		if (off && removexattr(e->fts_path, NAME, XATTR_NOFOLLOW) && errno != ENOATTR) failed++;
		[found addObject:flag(@(e->fts_path))];
	}
	if (t) fts_close(t);
	NSMutableArray *said = [NSMutableArray array];
	for (NSString *f in [found.allObjects sortedArrayUsingSelector:@selector(compare:)]) [said addObject:[NSString stringWithFormat:@"%lu %@", (unsigned long) [found countForObject:f], f]];
	if (failed) [said addObject:[NSString stringWithFormat:@"%d refused", failed]];
	return said.count ? [said componentsJoinedByString:@", "] : @"nothing there";
}
static NSString *own(void)
{
	void *p = CALL(void *, qtn_proc_alloc); return CALL(int, qtn_proc_init_with_self, p) ? @"none" : [NSString stringWithFormat:@"%x", CALL(unsigned, qtn_proc_get_flags, p)];
}
static int run(NSArray<NSString *> *args)
{
	char *a[16] = { 0 }; int k = 0; for (NSString *s in args) a[k++] = (char *) s.fileSystemRepresentation;
	pid_t p; int s, r = posix_spawn(&p, a[0], NULL, NULL, a, environ); if (r) return 1000 + r;
	waitpid(p, &s, 0); return WIFEXITED(s) ? WEXITSTATUS(s) : 128 + WTERMSIG(s);
}
#ifdef HELPER
static void answer(xpc_connection_t c, xpc_object_t m)
{
	const char *w = xpc_dictionary_get_string(m, "way"), *z = xpc_dictionary_get_string(m, "from"), *t = xpc_dictionary_get_string(m, "to");
	NSString *way = @(w ?: ""), *from = @(z ?: ""), *to = @(t ?: ""); NSMutableString *out = [NSMutableString string];
#define SAY(...) [out appendFormat:@"  helper: %@\n", [NSString stringWithFormat:__VA_ARGS__]]
	SAY(@"its own flag: %@, asked to: %@", own(), way);
	NSString *staging = [to stringByAppendingPathExtension:@"new"], *app = [staging stringByAppendingPathComponent:@"New.app"];
	if ([way isEqual:@"noqtn"] || [way isEqual:@"plain"] || [way isEqual:@"into"]) {
		if ([way isEqual:@"into"]) { staging = to; app = [to stringByAppendingPathComponent:@"New.app"]; }
		SAY(@"the archive's flag: %@", flag(from));
		NSMutableArray *a = [@[@"/usr/bin/ditto", @"-x", @"-k"] mutableCopy]; if (![way isEqual:@"plain"]) [a addObject:@"--noqtn"]; [a addObjectsFromArray:@[from, staging]];
		SAY(@"ditto ended with %d", run(a)); SAY(@"unpacked: %@", under(app, NO));
		if ([way isEqual:@"noqtn"]) SAY(@"after taking the flags off: %@", under(app, YES));
	}
	if ([way isEqual:@"swap"]) app = from;
	if (![way isEqual:@"into"]) {
		int r = renamex_np(app.fileSystemRepresentation, to.fileSystemRepresentation, RENAME_SWAP); SAY(@"swapped in: %s", r ? strerror(errno) : "yes"); SAY(@"installed: %@", under(to, NO));
	}
	xpc_object_t reply = xpc_dictionary_create_reply(m); xpc_dictionary_set_string(reply, "said", out.UTF8String); xpc_connection_send_message(c, reply);
}
static void peer(xpc_connection_t c)
{
	xpc_connection_set_event_handler(c, ^(xpc_object_t m) { if (xpc_get_type(m) == XPC_TYPE_DICTIONARY) @autoreleasepool { answer(c, m); } }); xpc_connection_resume(c);
}
int main(void) { xpc_main(peer); }
#else
#undef SAY
#define SAY(...) do { printf("  app: %s\n", [NSString stringWithFormat:__VA_ARGS__].UTF8String); fflush(stdout); } while (0)
static void ask(NSString *way, NSString *from, NSString *to)
{
	static xpc_connection_t c; if (!c) { c = xpc_connection_create(SERVICE, NULL); xpc_connection_set_event_handler(c, ^(xpc_object_t e) {}); xpc_connection_resume(c); }
	xpc_object_t m = xpc_dictionary_create(NULL, NULL, 0); xpc_dictionary_set_string(m, "way", way.UTF8String); xpc_dictionary_set_string(m, "from", from.fileSystemRepresentation); xpc_dictionary_set_string(m, "to", to.fileSystemRepresentation);
	xpc_object_t r = xpc_connection_send_message_with_reply_sync(c, m);
	if (xpc_get_type(r) == XPC_TYPE_DICTIONARY) printf("%s", xpc_dictionary_get_string(r, "said")); else SAY(@"no answer: %s", xpc_dictionary_get_string(r, XPC_ERROR_KEY_DESCRIPTION));
	fflush(stdout);
}
int main(int n, char **v)
{
	@autoreleasepool {
		if (n < 3) return 2;
		NSString *way = @(v[1]), *to = [@(v[2]) stringByAppendingPathComponent:@"New.app"], *tmp = NSTemporaryDirectory(); NSFileManager *files = NSFileManager.defaultManager;
		NSString *mine = [tmp stringByAppendingPathComponent:NSUUID.UUID.UUIDString], *zip = [mine stringByAppendingPathComponent:@"New.zip"];
		[files createDirectoryAtPath:mine withIntermediateDirectories:YES attributes:nil error:NULL];
		SAY(@"its own flag: %@, sandboxed: %@", own(), getenv("APP_SANDBOX_CONTAINER_ID") ? @"yes" : @"no");
		// (the download: the app writes the archive itself)
		[[NSData dataWithContentsOfFile:[NSBundle.mainBundle pathForResource:@"New" ofType:@"zip"]] writeToFile:zip atomically:NO]; SAY(@"the archive it wrote: %@", flag(zip));
		if ([way isEqual:@"noqtn"] || [way isEqual:@"plain"]) ask(way, zip, to);
		else if ([way isEqual:@"self"]) {
			SAY(@"ditto ended with %d", run(@[@"/usr/bin/ditto", @"-x", @"-k", zip, mine])); NSString *app = [mine stringByAppendingPathComponent:@"New.app"]; SAY(@"unpacked: %@", under(app, NO)); ask(@"swap", app, to);
		} else if ([way isEqual:@"moved"]) {
			NSString *holder = [mine stringByAppendingPathComponent:@"holder"]; ask(@"into", zip, holder);
#define LOOK(what, p) do { SAY(@"%s: the folder %@; the app in it %@; everything in that: %@", what, flag(p), flag([p stringByAppendingPathComponent:@"New.app"]), under([p stringByAppendingPathComponent:@"New.app/Contents"], NO)); } while (0)
			LOOK("before", holder);
			NSString *there = [mine stringByAppendingPathComponent:@"moved"]; SAY(@"renames the folder: %s", rename(holder.fileSystemRepresentation, there.fileSystemRepresentation) ? strerror(errno) : "yes"); LOOK("after", there);
			NSString *group = [files containerURLForSecurityApplicationGroupIdentifier:@GROUP].path, *shared = [group stringByAppendingPathComponent:NSUUID.UUID.UUIDString];
			if (!group) SAY(@"no folder for its app group");
			else { SAY(@"renames it into its app group's folder: %s", rename(there.fileSystemRepresentation, shared.fileSystemRepresentation) ? strerror(errno) : "yes"); LOOK("there", shared); if (!access(shared.fileSystemRepresentation, F_OK)) there = shared; }
			NSString *app = [there stringByAppendingPathComponent:@"New.app"], *own = [there stringByAppendingPathComponent:@"Own.app"]; SAY(@"renames the app itself: %s", rename(app.fileSystemRepresentation, own.fileSystemRepresentation) ? strerror(errno) : "yes"); SAY(@"then: the app %@; everything in it: %@", flag(own), under([own stringByAppendingPathComponent:@"Contents"], NO));
			ask(@"swap", own, to);
		}
		[files removeItemAtPath:mine error:NULL];
	}
	return 0;
}
#endif

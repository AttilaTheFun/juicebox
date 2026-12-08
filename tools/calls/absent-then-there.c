// A name that is not in a directory, asked for again and again, and then made: it is found at once, under its own
// spelling and under another case (the file system does not tell cases apart), and gone again when it is removed.
// The path translation remembers which names a directory does not have (a start of any program asks for some 130
// libraries that are not files); this checks that what it remembers never outlives a change of the directory.
// (In /private/tmp as written: a path through a link, /tmp, is not remembered.)
// xcrun clang -O1 -o absent-then-there absent-then-there.c && ./absent-then-there     (exit status 0; about 50 s)
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static char directory[64];

static int there(const char* name)
{
	char path[128];
	struct stat st;
	snprintf(path, sizeof(path), "%s/%s", directory, name);
	return stat(path, &st) == 0;
}

static void make(const char* name)
{
	char path[128];
	snprintf(path, sizeof(path), "%s/%s", directory, name);
	close(open(path, O_WRONLY | O_CREAT, 0644));
}

static void take(const char* name)
{
	char path[128];
	snprintf(path, sizeof(path), "%s/%s", directory, name);
	unlink(path);
}

static int wrong;
static void say(const char* what, int ok)
{
	printf("%s: %s\n", what, ok ? "right" : "WRONG");
	wrong += !ok;
}

int main(void)
{
	snprintf(directory, sizeof(directory), "/private/tmp/absent.%d", (int) getpid());
	mkdir(directory, 0755);
	make("other");
	sleep(2); // (a directory changed within the last second is not remembered)
	int missing = 0;
	for (int i = 0; i < 1000; i++)
		missing += !there("Library.dylib");
	say("asked a thousand times for a name that is not there", missing == 1000);
	make("Library.dylib");
	say("made: there under its own spelling", there("Library.dylib"));
	say("and under another case", there("library.DYLIB"));
	say("another name is still not there", !there("Library2.dylib"));
	take("Library.dylib");
	say("removed: gone", !there("Library.dylib") && !there("library.dylib"));
	sleep(2);
	missing = 0;
	for (int i = 0; i < 1000; i++)
		missing += !there("library.dylib");
	say("and still gone a thousand times later", missing == 1000);
	char from[128], to[128];
	snprintf(from, sizeof(from), "%s/other", directory);
	snprintf(to, sizeof(to), "%s/library.dylib", directory);
	rename(from, to);
	say("another file renamed to the name: there", there("Library.dylib") && !there("other"));
	sleep(2);
	missing = 0;
	for (int i = 0; i < 1000; i++)
		missing += !there("other");
	say("its old name is not there a thousand times", missing == 1000);
	symlink("library.dylib", from);
	say("a link made under the old name: there", there("OTHER"));
	take("other");
	take("library.dylib");
	// The race: a name asked for and not there, and made in the same instant, many times over. A list of a
	// directory's names that is remembered must not outlive a change made in the same tick of the clock it was
	// listed in (a directory's time moves in ticks of a few milliseconds). Without a pause the directory has just
	// changed each time; with one it has been quiet for two seconds, which is when a list is remembered.
	int found = 0, absent_first = 0;
	char name[32];
	for (int i = 0; i < 3000; i++)
	{
		snprintf(name, sizeof(name), "fast%d", i);
		absent_first += !there(name);
		make(name);
		found += there(name);
		take(name);
	}
	say("made in the same instant as it was asked for, 3000 times: found each time", found == 3000 && absent_first == 3000);
	found = absent_first = 0;
	for (int i = 0; i < 20; i++)
	{
		sleep(2);
		snprintf(name, sizeof(name), "quiet%d", i);
		for (int j = 0; j < 50; j++)
			absent_first += !there(name); // (listed, remembered, and answered from what is remembered)
		make(name);
		found += there(name);
		for (int j = 0; j < 20; j++)
		{
			char other[32];
			snprintf(other, sizeof(other), "burst%d-%d", i, j);
			make(other);
			found += there(other);
			take(other);
		}
		take(name);
	}
	say("after two quiet seconds, 20 times: found at once, and 20 more made right behind it", found == 20 * 21 && absent_first == 20 * 50);
	rmdir(directory);
	return wrong != 0;
}

// A file's ID leads back to its path (fsgetpath) however many other files were looked at since, wherever it was moved to,
// and to nothing once the file is gone. coreservicesd names files by ID: half a minute after a boot, once Spotlight
// had looked at more files than darling-xnu's table held, `osascript -l JavaScript` found "no such component".
//   xcrun clang -O1 -o many-file-ids many-file-ids.c && ./many-file-ids [files]        in a directory of its own
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/attr.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

extern ssize_t fsgetpath(char*, size_t, fsid_t*, uint64_t);

enum { FOLDERS = 40 };
static fsid_t volume;
static int wrong;

static unsigned long long id_of(const char* path)
{
	struct attrlist list = { ATTR_BIT_MAP_COUNT, 0, ATTR_CMN_FILEID };
	struct { unsigned int length; unsigned long long id; } __attribute__((packed)) answer;
	return getattrlist(path, &list, &answer, sizeof(answer), FSOPT_NOFOLLOW) == 0 ? answer.id : 0;
}

static int leads_to(unsigned long long id, const char* path)
{
	char found[1024];
	return fsgetpath(found, sizeof(found), &volume, id) > 0 && strcmp(found, path) == 0;
}

static void check(const char* what, int bad, int of)
{
	printf("%s: %d of %d wrong\n", what, bad, of);
	wrong |= bad != 0;
}

// Microseconds for each lookup of the removed files' IDs, three times over.
static double removed_lookups(const unsigned long long* ids, int files, int* found)
{
	int lookups = 0;
	unsigned long long start = clock_gettime_nsec_np(CLOCK_MONOTONIC);
	for (int turn = 0; turn < 3; turn++)
		for (int i = 0; i < files; i += FOLDERS, lookups++)
		{
			char path[1024];
			*found += fsgetpath(path, sizeof(path), &volume, ids[i + 3]) > 0;
		}
	return (clock_gettime_nsec_np(CLOCK_MONOTONIC) - start) / 1e3 / lookups;
}

int main(int argc, char** argv)
{
	int files = argc > 1 ? atoi(argv[1]) : 40000;
	unsigned long long* ids = calloc(files, sizeof(*ids));
	char here[900], path[1024];
	struct statfs fs;
	if (!ids || !realpath(".", here) || statfs(".", &fs) != 0)
		return perror("here"), 2;
	volume = fs.f_fsid;
	for (int d = 0; d < FOLDERS; d++)
	{
		snprintf(path, sizeof(path), "%s/many-%d", here, d);
		if (mkdir(path, 0755) != 0)
			return perror(path), 2;
	}
	for (int i = 0; i < files; i++)
	{
		snprintf(path, sizeof(path), "%s/many-%d/%d", here, i % FOLDERS, i);
		int fd = open(path, O_CREAT | O_EXCL | O_WRONLY, 0644);
		if (fd < 0)
			return perror(path), 2;
		close(fd);
		ids[i] = id_of(path);
	}
	int bad = 0;
	for (int i = 0; i < files; i++)
	{
		snprintf(path, sizeof(path), "%s/many-%d/%d", here, i % FOLDERS, i);
		bad += !leads_to(ids[i], path);
	}
	check("each file's ID leads to it", bad, files);

	// folders 0 (twice), and 1 and 2 changing places
	char to[1024];
	snprintf(path, sizeof(path), "%s/many-0", here), snprintf(to, sizeof(to), "%s/moved", here), rename(path, to);
	snprintf(path, sizeof(path), "%s/moved-again", here), rename(to, path);
	snprintf(path, sizeof(path), "%s/many-1", here), snprintf(to, sizeof(to), "%s/many-2", here);
	int swapped = renamex_np(path, to, RENAME_SWAP) == 0;
	int moved = 0, exchanged = 0, of = 0;
	for (int i = 0; i < files; i += FOLDERS, of++)
	{
		snprintf(path, sizeof(path), "%s/moved-again/%d", here, i);
		moved += !leads_to(ids[i], path);
		snprintf(path, sizeof(path), "%s/many-2/%d", here, i + 1);
		exchanged += !swapped || !leads_to(ids[i + 1], path);
	}
	check("in a folder that was moved twice", moved, of);
	check("in a folder that changed places with another", exchanged, of);

	int gone = 0;
	for (int i = 0; i < files; i += FOLDERS)
	{
		snprintf(path, sizeof(path), "%s/many-3/%d", here, i + 3), unlink(path);
		close(open(path, O_CREAT | O_WRONLY, 0644)); // another file in its place
		char found[1024];
		gone += fsgetpath(found, sizeof(found), &volume, ids[i + 3]) > 0;
	}
	check("a removed file's ID leads nowhere", gone, of);

	// The dearest lookup: a removed file seen before 4096 folder moves (as many as the table keeps), each of which
	// could have moved it. A tool may do thousands, so they have a limit, far over what they take.
	double before = removed_lookups(ids, files, &gone);
	snprintf(path, sizeof(path), "%s/turns-a", here), snprintf(to, sizeof(to), "%s/turns-b", here);
	mkdir(path, 0755);
	int turned = 0;
	for (int i = 0; i < 4096; i++)
		turned += rename(i % 2 ? to : path, i % 2 ? path : to) == 0;
	gone = 0;
	double after = removed_lookups(ids, files, &gone);
	check("and nowhere after 4096 moves of a folder", gone + (turned != 4096), 3 * of);
	printf("a removed file's lookup: %.0f microseconds before the moves, %.0f after\n", before, after);
	check("the time after, against 2000 microseconds", after > 2000, 1);
	return wrong;
}

// A program asks about its own signature in one thread while another forks, and the children ask as well. What answers had one buffer for all
// callers, under a lock: a child made while the other thread held it waited for ever. Each child has 10 seconds. The same with a
// program that isn't as it was signed, mapped as code: what is known of such files is kept for the process.
//
//   xcrun clang -O signature-fork.c -o signature-fork && ./signature-fork
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

int csops(pid_t pid, unsigned int operation, void* data, size_t size);
enum { CHILDREN = 200, ENTITLEMENTS = 7, IDENTITY = 11 };
static volatile int over;
static int changed = -1; // (this program's file, with one byte changed)
static const char mark[] = "a byte to change, not used otherwise";

static void make_changed(const char* own)
{
	char path[] = "/tmp/signature-fork.XXXXXX";
	int fd = open(own, O_RDONLY);
	struct stat about;
	if (fd < 0 || fstat(fd, &about) != 0)
		return;
	char* file = malloc(about.st_size);
	char* at = read(fd, file, about.st_size) == about.st_size ? memmem(file, about.st_size, mark, sizeof(mark)) : NULL;
	close(fd);
	changed = at ? mkstemp(path) : -1;
	if (changed < 0)
		return;
	unlink(path);
	*at = 'A';
	write(changed, file, about.st_size);
	free(file);
}

static void ask(void)
{
	char data[4096];
	csops(0, ENTITLEMENTS, data, sizeof(data));
	csops(0, IDENTITY, data, sizeof(data));
}
static void* asks(void* nothing) { while (!over) ask(); return NULL; }

static void map(void)
{
	void* code = mmap(NULL, 16384, PROT_READ | PROT_EXEC, MAP_PRIVATE, changed, 0);
	if (code != MAP_FAILED)
		munmap(code, 16384);
}
static void* maps(void* nothing) { while (!over) map(); return NULL; }

int main(int count, char** arguments)
{
	pthread_t threads[4];
	int hung = 0;
	make_changed(arguments[count - 1]);
	if (changed < 0)
	{
		puts("WRONG the changed copy can't be made");
		return 1;
	}
	for (int i = 0; i < 4; i++)
		pthread_create(&threads[i], NULL, i % 2 ? asks : maps, NULL);
	for (int i = 0; i < CHILDREN && !hung; i++)
	{
		int status;
		pid_t child = fork();
		if (child == 0)
		{
			signal(SIGALRM, SIG_DFL);
			alarm(10);
			ask();
			map();
			_exit(0);
		}
		if (waitpid(child, &status, 0) != child || status != 0)
			hung = i + 1;
	}
	over = 1;
	for (int i = 0; i < 4; i++)
		pthread_join(threads[i], NULL);
	if (hung)
		printf("WRONG child %d of %d never heard about its signature\n", hung, CHILDREN);
	else
		printf("ok    %d children asked about their signature while their parent did\n", CHILDREN);
	return hung != 0;
}

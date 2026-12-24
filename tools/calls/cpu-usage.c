// The CPU a process uses, as ps -o %cpu and a program that asks thread_info see it: about all of one CPU for a child that
// spins, about none for one that spun and then went to sleep, or has slept from the start.
#include <mach/mach.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static pid_t child(int spin_seconds)
{
	pid_t pid = fork();
	if (pid == 0)
	{
		time_t end = time(NULL) + spin_seconds;
		while (time(NULL) < end)
			;
		for (;;)
			sleep(100);
	}
	return pid;
}

static double ps(pid_t pid)
{
	char command[64], line[64] = "";
	snprintf(command, sizeof(command), "/bin/ps -o %%cpu= -p %d", pid);
	FILE* f = popen(command, "r");
	if (f)
	{
		fgets(line, sizeof(line), f);
		pclose(f);
	}
	return line[0] ? atof(line) : -1;
}

int main(void)
{
	pid_t busy = child(1000), rested = child(2), idle = child(0);
	sleep(5);
	double b = ps(busy), r = ps(rested), i = ps(idle);

	// its own: a thread that spins, asked while it does
	thread_basic_info_data_t info;
	mach_msg_type_number_t count = THREAD_BASIC_INFO_COUNT;
	for (time_t end = time(NULL) + 2; time(NULL) < end;)
		;
	thread_info(mach_thread_self(), THREAD_BASIC_INFO, (thread_info_t) &info, &count);

	kill(busy, SIGKILL), kill(rested, SIGKILL), kill(idle, SIGKILL);
	while (wait(NULL) > 0)
		;
	int good = b >= 60 && r >= 0 && r < 5 && i >= 0 && i < 5 && info.cpu_usage >= TH_USAGE_SCALE * 6 / 10;
	printf("spinning %.1f%%, spun then slept %.1f%%, asleep %.1f%%, this thread %.1f%%: %s\n", b, r, i, info.cpu_usage / 10.0, good ? "right" : "WRONG");
	return !good;
}

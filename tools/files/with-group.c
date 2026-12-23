// Runs a program as tester (501:20) with one more group, given by its number: 0 (wheel) as well as any other.
// As root:
//
//     clang -o with-group with-group.c && ./with-group 0 /usr/bin/id -u
//
// (juicebox run 51257806732: with wheel, and /root open to others but not to its group, the program couldn't open "/")
#include <grp.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

int main(int count, char** arguments)
{
	if (count < 3)
		return fprintf(stderr, "with-group <group> <program> [arguments]\n"), 2;
	gid_t groups[2] = {20, (gid_t) atoi(arguments[1])};
	if (setgroups(2, groups) != 0 || setgid(20) != 0 || setuid(501) != 0)
		return perror("with-group"), 1;
	execv(arguments[2], arguments + 2);
	return perror(arguments[2]), 1;
}

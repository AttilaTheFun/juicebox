// juicebox: what applejuice's boot asks of Linux that Swift reaches awkwardly (cpu_set_t, posix_spawn's flags).
#ifndef CHOST_H
#define CHOST_H
#include <sys/types.h>

// Holds this process (and what it starts) to the first `count` of the processors it may run on, if it may run on
// more. Returns the number it is held to, 0 if nothing changed, -1 on error.
int chost_pin_first_cpus(int count);

// Starts `path` with `argv` and `envp` in a session of its own (setsid), stdin from /dev/null and stdout and stderr to
// `output` (appended). Returns its pid, or -1 (errno set).
pid_t chost_spawn_session(const char* path, char* const argv[], char* const envp[], const char* output);

#endif

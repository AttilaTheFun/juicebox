// spawnlog: interposed (DYLD_INSERT_LIBRARIES): logs each posix_spawn / posix_spawnp / execve of this process (program,
// arguments, result) to $PASSDUMP_DIR/spawn-<pid>. Public libc API only.
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
static void logSpawn(const char *how, const char *path, char *const argv[], int r) {
    const char *dir = getenv("PASSDUMP_DIR");
    if (!dir) return;
    char p[512]; snprintf(p, sizeof p, "%s/spawn-%d", dir, getpid());
    FILE *f = fopen(p, "a");
    if (!f) return;
    fprintf(f, "%s %s ->%d:", how, path, r);
    for (int i = 0; argv && argv[i] && i < 12; i++) fprintf(f, " [%s]", argv[i]);
    fprintf(f, "\n");
    fclose(f);
}
static int my_spawn(pid_t *pid, const char *path, const posix_spawn_file_actions_t *fa, const posix_spawnattr_t *at, char *const argv[], char *const envp[]) {
    int r = posix_spawn(pid, path, fa, at, argv, envp);
    logSpawn("spawn", path, argv, r);
    return r;
}
static int my_spawnp(pid_t *pid, const char *path, const posix_spawn_file_actions_t *fa, const posix_spawnattr_t *at, char *const argv[], char *const envp[]) {
    int r = posix_spawnp(pid, path, fa, at, argv, envp);
    logSpawn("spawnp", path, argv, r);
    return r;
}
__attribute__((used)) static struct { const void *n, *o; } interposers[] __attribute__((section("__DATA,__interpose"))) = {
    { (const void *)my_spawn, (const void *)posix_spawn },
    { (const void *)my_spawnp, (const void *)posix_spawnp },
};

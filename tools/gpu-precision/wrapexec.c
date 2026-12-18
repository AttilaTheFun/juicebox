// wrapexec: installed in place of a program (renamed <name>-real beside it), runs it with its own name and every
// variable it was given, plus the KEY=VALUE lines of /Users/runner/surf/wrap.<name>.env (appending to
// DYLD_INSERT_LIBRARIES when both have it). Unlike a script through /bin/zsh, nothing is stripped (zsh is protected
// by SIP, so DYLD_* variables never reach what it starts).
#include <libgen.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <mach-o/dyld.h>
int main(int argc, char **argv) {
    char self[4096]; uint32_t n = sizeof self;
    if (_NSGetExecutablePath(self, &n)) return 127;
    char real[4200]; snprintf(real, sizeof real, "%s-real", self);
    char name[1024]; snprintf(name, sizeof name, "%s", basename(self));
    char conf[2048]; snprintf(conf, sizeof conf, "/Users/runner/surf/wrap.%s.env", name);
    FILE *f = fopen(conf, "r");
    char line[4096];
    while (f && fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        char *eq = strchr(line, '=');
        if (!eq || line[0] == '#') continue;
        *eq = 0;
        const char *old = getenv(line);
        if (old && !strcmp(line, "DYLD_INSERT_LIBRARIES")) {
            char both[8192]; snprintf(both, sizeof both, "%s:%s", eq + 1, old);
            setenv(line, both, 1);
        } else setenv(line, eq + 1, 1);
    }
    if (f) fclose(f);
    argv[0] = self;
    execv(real, argv);
    perror("wrapexec");
    return 127;
}

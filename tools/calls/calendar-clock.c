// calendar-clock: Mach's calendar clock gives the time of day, as time() does; the system clock counts. In juicebox it stood at 0 (S75).
//
//   xcrun clang -o /tmp/calendar-clock calendar-clock.c && /tmp/calendar-clock
#include <mach/clock.h>
#include <mach/mach.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
static kern_return_t get(clock_id_t id, mach_timespec_t *t) {
    clock_serv_t c; kern_return_t kr = host_get_clock_service(mach_host_self(), id, &c);
    if (kr) return kr;
    kr = clock_get_time(c, t); mach_port_deallocate(mach_task_self(), c); return kr;
}
int main(void) {
    mach_timespec_t s = {0}, c = {0};
    kern_return_t a = get(SYSTEM_CLOCK, &s), b = get(CALENDAR_CLOCK, &c); long off = labs((long)c.tv_sec - (long)time(NULL));
    printf("system clock: %d, %u s; calendar clock: %d, %u.%09d, off by %ld s: %s\n", a, s.tv_sec, b, c.tv_sec, c.tv_nsec, off, !a && !b && off <= 1 ? "right" : "WRONG");
    return a || b || off > 1;
}

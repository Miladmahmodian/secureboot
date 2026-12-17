#include "hooks.h"

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char g_armed[3] = "";
static long g_target = 1;
static long g_hits = 0;

static long g_crash_after = -1;
static long g_steps = 0;

static void die(const char *what, long n)
{
    fprintf(stderr, "[hook] %s (#%ld): process killed\n", what, n);
    fflush(stderr);
    raise(SIGKILL);
}

int hook_arm(const char *spec)
{
    size_t n = strcspn(spec, "@");
    long target = 1;

    if (n != 2 || spec[0] != 'F' || spec[1] < '1' || spec[1] > '4') {
        return -1;
    }
    if (spec[n] == '@') {
        char *end;
        target = strtol(spec + n + 1, &end, 10);
        if (*end != '\0' || end == spec + n + 1 || target < 1) {
            return -1;
        }
    }
    memcpy(g_armed, spec, 2);
    g_armed[2] = '\0';
    g_target = target;
    g_hits = 0;
    return 0;
}

void hook_crash_after(long steps)
{
    g_crash_after = steps;
    g_steps = 0;
}

void hook_point(const char *name)
{
    if (name == NULL || g_armed[0] == '\0' || strcmp(name, g_armed) != 0) {
        return;
    }
    if (++g_hits == g_target) {
        die(name, g_hits);
    }
}

void hook_flash_step(void)
{
    if (g_crash_after >= 0 && ++g_steps == g_crash_after) {
        die("flash step", g_steps);
    }
}

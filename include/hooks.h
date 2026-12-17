#ifndef HOOKS_H
#define HOOKS_H

/*
 * Interruption hooks for fault testing. A hit kills the process with SIGKILL
 * (no cleanup, no stdio flush), like a power loss. Everything the flash layer
 * has written up to that moment is already in the file.
 *
 *   --hook F1[@n]      after half of the image programming in INSTALL
 *   --hook F2[@n]      after the trial record is synced (pending -> trial)
 *   --hook F3[@n]      after half of the CONFIRM commit record is programmed
 *   --hook F4[@n]      after the CONFIRM commit is synced, before the reply
 *   --crash-after N    after the N-th durable flash step (erase, or one half
 *                      of a program), wherever that happens to be
 *
 * "@n" means "on the n-th time this hook is reached" (default 1).
 * Hook points never change behaviour when nothing is armed.
 */

/* Returns 0 on success, -1 if the spec is not F1..F4[@n]. */
int  hook_arm(const char *spec);
void hook_crash_after(long steps);

void hook_point(const char *name);      /* name may be NULL */
void hook_flash_step(void);             /* called by the flash layer */

#endif

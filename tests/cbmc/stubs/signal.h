#pragma once
#include <sys/types.h>
#define SIGUSR2 12
typedef void (*sighandler_t)(int);
static inline sighandler_t signal(int, sighandler_t) { return (sighandler_t)0; }
extern "C" int cbmc_kill_hook(pid_t pid, int sig);
static inline int kill(pid_t pid, int sig) { return cbmc_kill_hook(pid, sig); }

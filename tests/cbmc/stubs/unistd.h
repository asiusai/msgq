#pragma once
#include <stddef.h>
#include <sys/types.h>
#include <time.h>
static inline int close(int) { return 0; }
static inline int ftruncate(int, long) { return 0; }
static inline pid_t getpid(void) { return 1; }

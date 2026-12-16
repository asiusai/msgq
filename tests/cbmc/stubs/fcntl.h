#pragma once
#define O_RDWR 2
#define O_CREAT 64
static inline int open(const char *, int, ...) { return -1; }

#pragma once
#define PROT_READ 1
#define PROT_WRITE 2
#define MAP_SHARED 1
#define MAP_FAILED ((void *)-1)
static inline void *mmap(void *, size_t, int, int, int, long) { return MAP_FAILED; }
static inline int munmap(void *, size_t) { return 0; }

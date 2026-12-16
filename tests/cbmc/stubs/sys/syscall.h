#pragma once
#include <cstdint>
#define SYS_gettid 186
#define SYS_tkill 200
long cbmc_syscall_hook(long number);
long cbmc_syscall_hook(long number, uint32_t tid, int sig);
#define syscall cbmc_syscall_hook

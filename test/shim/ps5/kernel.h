/* Stand-in for the payload SDK's <ps5/kernel.h>, for the PC test (test/mock.c). */
#include <stdint.h>
#include <sys/types.h>
intptr_t kernel_dynlib_dlsym(pid_t pid, uint32_t handle, const char *symbol);

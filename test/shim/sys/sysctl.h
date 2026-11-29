/* Stand-in for the console's <sys/sysctl.h>, for the PC test (test/mock.c). */
#include <stddef.h>
#define CTL_KERN 1
#define KERN_PROC 14
#define KERN_PROC_PID 1
#define KERN_PROC_PROC 8
int sysctl(const int *mib, unsigned n, void *old, size_t *oldlen, const void *newp, size_t newlen);

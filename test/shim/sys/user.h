/* Stand-in for the console's <sys/user.h>, for the PC test (test/mock.c). */
struct kinfo_proc {
    int ki_structsize;
    int ki_pid;
    char ki_stat;
    char ki_comm[20];
};

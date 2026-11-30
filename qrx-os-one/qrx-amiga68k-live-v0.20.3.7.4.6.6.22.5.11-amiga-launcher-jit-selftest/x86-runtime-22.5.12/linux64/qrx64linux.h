/* QRX OS One - Linux x86-64 user-mode personality for qrx64core. See qrx64linux.c. */
#ifndef QRX64LINUX_H
#define QRX64LINUX_H
#include "../core/qrx64core.h"
typedef struct lx64opts {
    const char *root;      /* guest "/" maps to this host directory ("" = host /) */
    int trace;             /* 1 = log system calls to stderr */
    uint64_t budget;       /* instruction budget, 0 = unlimited */
} lx64opts;
/* Returns the exit status, 139 on a guest fault, 127 when the program cannot be loaded. */
int lx64_run(const lx64opts *o, const char *path, int argc, char **argv, char **envp);
#endif

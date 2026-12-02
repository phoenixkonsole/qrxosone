/* qrxcode-server links libqrxaroscompat's qrxnet.c, qrxfd.c and qrxaroscompat.c, not its shared
 * memory part (qrxshm.c needs <sys/mman.h> of the newer AROS SDK). qrxnet.c asks these three
 * whether a descriptor is shared memory: here none is. */
#ifdef __AROS__
int qrx_is_shm_fd(int fd) { (void)fd; return 0; }
int qrx_shm_close(int fd) { (void)fd; return -1; }
int qrx_shm_fcntl(int fd, int cmd, long arg) { (void)fd; (void)cmd; (void)arg; return -1; }
#endif

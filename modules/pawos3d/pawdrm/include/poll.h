/* pawdrm: Mesa's libsync.h waits for sync files with poll. The door has no such files yet, so nothing gets here */
#pragma once
#include <errno.h>
#define POLLIN 1
#define POLLOUT 4
#define POLLERR 8
#define POLLNVAL 0x20
struct pollfd { int fd; short events, revents; };
static inline int poll(struct pollfd *fds, unsigned count, int timeout) { errno = ENOSYS; return -1; }

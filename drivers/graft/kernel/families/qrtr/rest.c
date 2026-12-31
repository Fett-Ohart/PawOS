// SPDX-License-Identifier: GPL-2.0-only
/* The words of ../net/nosock.c that socket.c doesn't have. Nobody comes by here; if somebody does, the log says so. */
void graft_missing(const char *name);
#define NOTHING(n) long n(void) { graft_missing(#n); return 0; }
#define REFUSE(n)  long n(void) { graft_missing(#n); return -38; }

NOTHING(__sk_mem_reclaim) NOTHING(__sock_wfree) NOTHING(sock_efree) NOTHING(sock_edemux) NOTHING(tcp_wfree)
NOTHING(sk_page_frag_refill) NOTHING(sock_omalloc)
NOTHING(tcp_get_timestamping_opt_stats) REFUSE(sock_sendmsg) REFUSE(sock_no_sendmsg_locked) REFUSE(__zerocopy_sg_from_iter)
NOTHING(free_uid) NOTHING(file_ns_capable) NOTHING(iov_iter_bvec) NOTHING(iov_iter_revert) NOTHING(csum_and_copy_from_user)
REFUSE(splice_to_pipe) NOTHING(dst_release)
/* What only programs do with a socket */
REFUSE(datagram_poll) REFUSE(get_user_ifreq) REFUSE(put_user_ifreq) REFUSE(sock_gettstamp)
REFUSE(sock_no_accept) REFUSE(sock_no_listen) REFUSE(sock_no_mmap) REFUSE(sock_no_shutdown) REFUSE(sock_no_socketpair)

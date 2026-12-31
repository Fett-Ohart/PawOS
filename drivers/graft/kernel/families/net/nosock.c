// SPDX-License-Identifier: GPL-2.0-only
/*
 * Words around Linux's sockets. NT has sockets of its own, and our packets never belong to one of Linux's, so
 * nobody comes by here. If somebody does, the log says so. A family that brings real sockets (Bluetooth)
 * leaves this file out: "without OWN/families/net/nosock.c". No Linux headers here, as in ../../missing.c.
 */
void graft_missing(const char *name);
#define NOTHING(n) long n(void) { graft_missing(#n); return 0; }
#define REFUSE(n)  long n(void) { graft_missing(#n); return -38; }

NOTHING(__sk_mem_reclaim) NOTHING(__sock_wfree) NOTHING(sock_wfree) NOTHING(sock_efree) NOTHING(sock_edemux) NOTHING(tcp_wfree)
NOTHING(sk_error_report) NOTHING(sk_free) NOTHING(sk_page_frag_refill) NOTHING(skb_set_owner_w) NOTHING(sock_omalloc)
NOTHING(tcp_get_timestamping_opt_stats) REFUSE(sock_sendmsg) REFUSE(sock_no_sendmsg_locked) REFUSE(__zerocopy_sg_from_iter)
NOTHING(free_uid) NOTHING(file_ns_capable) NOTHING(iov_iter_bvec) NOTHING(iov_iter_kvec) NOTHING(iov_iter_revert) NOTHING(csum_and_copy_from_user)
REFUSE(splice_to_pipe) NOTHING(dst_release)

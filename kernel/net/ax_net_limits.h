/* SPDX-License-Identifier: GPL-3.0-only */
/* ax_net_limits.h - socket layer stage 1 limits (T033, S0, L10-W02). Design: docs/SOCKET-DESIGN.md D§1.5, 1.6, 2.4,
 * 2.6, 2.7, 5.3, 5.4. The numbers are proposals (docs/SOCKET-SLICES.md section 2); tests read them from here, so changing
 * one is a change of this file only. Linux reference values are in docs/SOCKET-COMPAT-TESTS.md. */
#ifndef AX_NET_LIMITS_H
#define AX_NET_LIMITS_H

#define AX_NET_STREAM_BUF          65536      /* stream ring size per direction (bytes) */
#define AX_NET_DGRAM_MAX_MSGS      16         /* datagram queue depth (messages) */
#define AX_NET_DGRAM_MAX_BYTES     65536      /* datagram queue size (bytes) and the largest single datagram */
#define AX_NET_IO_MAX              262144     /* largest byte count one send/recv call handles */
#define AX_NET_CMSG_MAX            4096       /* largest msg_controllen accepted */
#define AX_SCM_MAX_FD              253        /* fds in one SCM_RIGHTS message (Linux SCM_MAX_FD) */
#define AX_NET_INFLIGHT_PER_PROC   256        /* in-flight fd references one owner may hold */
#define AX_NET_INFLIGHT_GLOBAL     8192       /* in-flight fd references in total (also the bucket of owner 0) */
#define AX_NET_OWNERS_MAX          64         /* distinct owners in the accounting table */
#define AX_NET_DRAIN_MAX           65536      /* iterations of the deferred-release drain before it gives up and logs */

#endif /* AX_NET_LIMITS_H */

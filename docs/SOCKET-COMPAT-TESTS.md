<!-- SPDX-License-Identifier: MIT -->
# Socket layer stage 1: Linux semantics survey and test matrix (T033, L10-W02)

Scope: `socketpair(AF_UNIX, ...)` stream and datagram, `SCM_RIGHTS`, `sendmsg`/`recvmsg`/`send`/`recv`, `shutdown`,
`getsockopt`. Nothing here claims anything about Axiovarn: nothing runs there yet.

## Evidence tags
- **HOST-ORACLE**: a probe in `userspace/tests/syscall-compat/socket/socket.c` ran on host Linux 7.2.15 (x86-64, raw
  syscalls, no libc, `run-host.sh`) and the value in the "Linux result" column is what it returned. The probe is named
  in the "Probe" column. 82 tests, 3 consecutive clean runs (pass=82 fail=0), no fault, no new coredump entry from them.
- **SPEC-ONLY**: from man pages (socketpair(2), unix(7), cmsg(3), recvmsg(2)) and not run. Marked per row.
- Host Linux is the oracle, not a standard. Where Linux has a quirk, "Axiovarn stage 1" proposes keep (EXACT) or
  deviate (DEV). Proposals are for L10/W01 to accept or reject.

The socket syscalls are not yet in `kernel/include/ax/syscall.h`; the probe carries local `AXS_*` numbers (Linux
x86-64 values) to be replaced when the ABI headers gain them. Bad pointers are only ever passed TO syscalls that
return EFAULT, never dereferenced. SIGPIPE is ignored and every send uses MSG_NOSIGNAL. The first test sets
`PR_SET_DUMPABLE` 0. Every wait is MSG_DONTWAIT, SOCK_NONBLOCK, poll with a timeout or SO_RCVTIMEO.

## 1. socketpair creation
| Case | Linux result | Tag / probe | Stage 1 |
|---|---|---|---|
| stream, dgram, seqpacket, flags 0 | 0, two fds, lowest free numbers in order (n, n+1), full duplex | HOST sp_stream_basic, sp_dgram_basic, sp_seqpacket_basic, sp_fd_numbers_lowest_free | stream+dgram EXACT. **SOCK_SEQPACKET: propose CUT** (works on host, no stage 1 user: return ESOCKTNOSUPPORT). Probe documents the host behaviour only |
| SOCK_NONBLOCK / SOCK_CLOEXEC / both | O_NONBLOCK / FD_CLOEXEC set on BOTH fds; default none | HOST sp_flag_nonblock, sp_flag_cloexec, sp_flag_both | EXACT |
| F_SETFL O_NONBLOCK later | per open file description: the peer end is unaffected | HOST nonblock_via_fcntl_setfl | EXACT |
| AF_INET | EOPNOTSUPP | HOST sp_err_family | EXACT |
| AF_UNSPEC, 9999, -1 | EAFNOSUPPORT | HOST sp_err_family | EXACT |
| type SOCK_RDM(4), DCCP(6), 0 | ESOCKTNOSUPPORT | HOST sp_err_type | EXACT |
| unknown type/flag bits (99, 0x10000000) | EINVAL | HOST sp_err_type | EXACT |
| **AF_UNIX SOCK_RAW** | **succeeds, behaves as SOCK_DGRAM** (SO_TYPE = 2) | HOST sp_type_raw_is_dgram_on_host | **DEV propose: ESOCKTNOSUPPORT** |
| protocol 0 and 1 | both accepted | HOST sp_err_protocol | accept 0 only, 1 -> EPROTONOSUPPORT is a harmless DEV; either |
| protocol 2 (stream), 6 (dgram), -1 | EPROTONOSUPPORT | HOST sp_err_protocol | EXACT |
| sv NULL / 1 | EFAULT, no fd leaked (lowest free fd unchanged) | HOST sp_err_efault | EXACT |
| **sv contents after FAILURE** | **host writes the would-be fds [3,4] into sv even when the call fails**, but leaks no fd | HOST sp_err_family/type/protocol (volatile sv, fd-leak check; the write itself was seen in a scratch probe, `# AF_INET ret=-95 s0=3 s1=4`) | **DEV propose: leave sv untouched on failure** (callers must not read sv on error anyway) |
| EMFILE/ENFILE when out of fds | EMFILE | SPEC-ONLY (not probed: would need the per-process limit set around socketpair; see (a) below for recv) | EXACT, add a probe later |

## 2. Errors on bad or non-socket descriptors
| Case | Linux result | Tag / probe |
|---|---|---|
| sendmsg/recvmsg/sendto/recvfrom/shutdown/getsockopt on a pipe fd | ENOTSOCK | HOST err_enotsock_ebadf |
| same on a closed fd / fd -1 | EBADF | HOST err_enotsock_ebadf |
| EPIPE, EAGAIN, EMSGSIZE, ENOTCONN | see sections 3-5 | |

## 3. Stream semantics
| Case | Linux result | Tag / probe | Stage 1 |
|---|---|---|---|
| writes coalesce, partial read | 3+3+4 bytes read as 4 then 6; then EAGAIN | HOST stream_coalesces_and_partial_read | EXACT |
| zero-length read / write | 0 / 0, nothing queued, no EAGAIN | HOST stream_zero_length_ops | EXACT |
| empty, nonblocking | EAGAIN (read and recv) | HOST stream_eagain_nonblocking | EXACT |
| one 4 MiB nonblocking send | PARTIAL count (>0, <4 MiB), never EAGAIN while there is room; next send EAGAIN; after drain writable again, bytes in order | HOST stream_fill_partial_write_eagain_drain | EXACT (a send is partial, not all-or-nothing) |
| peer closed, no unread data | queued data still delivered, then 0, EOF is sticky; blocking read returns 0 at once | HOST stream_eof_after_peer_close, stream_close_without_unread_data_is_clean_eof | EXACT |
| **peer closed WITH UNREAD data in its receive queue** | survivor's first recv = **ECONNRESET**, next recv = 0, then send = EPIPE | HOST stream_close_with_unread_data_gives_econnreset | EXACT (or DEV: plain EOF, simpler; W01 chose EXACT) |
| send to closed peer | EPIPE with MSG_NOSIGNAL; with SIGPIPE ignored write() = EPIPE; default SIGPIPE kills | HOST stream_epipe_after_peer_close | EXACT (SIGPIPE delivery itself is not probed: it needs the signal path) |
| poll | empty: POLLOUT; data: POLLIN|POLLOUT; peer closed: POLLIN|POLLHUP, no POLLERR; empty poll with 20 ms times out with 0 | HOST stream_poll_events, stream_poll_timeout_bounded | SPEC for stage 1 (poll returns ENOSYS there) |
| MSG_PEEK, FIONREAD | peek does not consume; FIONREAD = bytes queued | HOST stream_peek_and_fionread | EXACT; FIONREAD optional |
| dup of an endpoint | closing the original keeps the connection (no EOF) until the last ref goes | HOST stream_dup_keeps_endpoint_open | EXACT |
| shutdown(SHUT_WR) | peer reads queued data then 0; own send EPIPE; reverse direction open; repeat = 0 | HOST shutdown_wr_gives_peer_eof | EXACT |
| shutdown(SHUT_RD) | own recv returns 0; PEER's send EPIPE; own send unaffected | HOST shutdown_rd_semantics | EXACT |
| shutdown(SHUT_RDWR), how = 3 / -1 | 0 / EINVAL; after peer closed still 0 | HOST shutdown_rdwr_and_errors | EXACT |
| **sendto WITH a destination address on a connected STREAM pair** | any non-empty address (existing path shape, AF_UNIX len 2, AF_INET, len 1): **EISCONN**, nothing queued. Bad address pointer EFAULT; addrlen -1 or 4096 (> 128) EINVAL. NULL address, or addrlen 0 (even with a non-NULL address), or NULL with addrlen 16: **ignored, send succeeds** | HOST sendto_addr_on_connected_stream | EXACT |
| lseek | ESPIPE | HOST lseek_on_socket_espipe | EXACT |
| unconnected `socket()` | send ENOTCONN, recv EINVAL, shutdown 0, getpeername ENOTCONN | HOST unconnected_socket_enotconn | only if stage 1 has socket(); ENOTCONN is NOT reachable through socketpair |
| bind/listen/accept/connect on a pair | listen EINVAL, accept EINVAL, connect EINVAL; **bind with a family-only address succeeds (autobind)** | HOST ops_on_pair_rejected | stage 1 has none of them: ENOSYS. DEV from Linux, documented |
| getsockname/getpeername | length 2, family AF_UNIX (unnamed) | HOST names_unnamed | EXACT |

## 4. Datagram semantics
| Case | Linux result | Tag / probe | Stage 1 |
|---|---|---|---|
| boundaries | one message per recv, never merged; empty queue EAGAIN | HOST dgram_boundaries | EXACT |
| truncation | recv(4) of 10: returns 4, MSG_TRUNC in msg_flags, rest discarded. With MSG_TRUNC in recv flags the return is the REAL length 10. Exact fit: no flag. Preset garbage in msg_flags is overwritten | HOST dgram_truncation | EXACT |
| MSG_PEEK|MSG_TRUNC with zero buffer | returns real size, not consumed; FIONREAD = next datagram size | HOST dgram_peek_trunc | EXACT, peek optional |
| zero-length datagram | send 0 returns 0; POLLIN; recv returns 0 and consumes it (not EOF); second recv EAGAIN | HOST dgram_empty_message | EXACT |
| EMSGSIZE | 4 MiB datagram: EMSGSIZE, nothing queued | HOST dgram_emsgsize | EXACT (limit is sndbuf-derived, 212992 on host; propose a fixed documented max) |
| queue full | nonblocking 64-byte sends hit EAGAIN after a bounded count; FIFO, nothing lost; writable again after drain | HOST dgram_queue_full_eagain_order | EXACT. net.unix.max_dgram_qlen on this host = 512 (read from /proc/sys/net/unix/max_dgram_qlen); stage 1 picks its own and documents it |
| **peer closed** | queued datagrams still delivered; then **EAGAIN, NOT 0/EOF**; poll shows nothing (no POLLHUP/POLLIN); **send = ECONNREFUSED** (not EPIPE). With SO_RCVTIMEO 50 ms a BLOCKING recv times out with EAGAIN (a closed dgram peer never wakes the reader) | HOST dgram_peer_close, rcvtimeo_blocking_recv_empty_and_after_peer_close | DEV risk: a blocking reader on a dgram pair would hang forever after peer close. Stage 1 may keep Linux (EXACT) but must document it. Stream pairs DO wake with EOF |
| **sendto WITH a destination address on a connected DGRAM pair** | **not EISCONN**: the address overrides the peer and is parsed and looked up. Nonexistent path: **ENOENT**; AF_UNIX len 2 (no path), AF_INET, len 1: **EINVAL**; bad pointer EFAULT; addrlen -1 / 4096 EINVAL; nothing queued by any failure. NULL address or addrlen 0 or NULL with len 16: ignored, goes to the connected peer. A SUCCESSFUL override needs a bound destination (bind/connect by name), not probed | HOST sendto_addr_on_connected_dgram | stage 1 has no names: propose EISCONN for ANY non-empty address on both types (DEV from Linux for dgram, simpler, documented); keep the NULL/len 0 = ignore rule EXACT |
| shutdown on dgram | SHUT_WR: own send EPIPE, other direction works. Peer shutdown(RDWR): still no POLLHUP | HOST shutdown_dgram, poll_dgram_pair | EXACT |
| poll | empty POLLOUT; with datagram POLLIN|POLLOUT | HOST poll_dgram_pair | SPEC |

## 5. getsockopt
| Case | Linux result | Tag / probe |
|---|---|---|
| SO_TYPE 1 / 2 / 5, SO_DOMAIN 1, SO_PROTOCOL 0, SO_ACCEPTCONN 0, both ends | as listed | HOST sockopt_type_domain_protocol |
| SO_ERROR 0; SO_SNDBUF = SO_RCVBUF = 212992 | | HOST sockopt_error_clear_and_bufs, queue_defaults_report |
| unknown SOL_SOCKET option | ENOPROTOOPT | HOST sockopt_errors |
| unknown level | EOPNOTSUPP | HOST sockopt_errors |
| optval NULL / optlen NULL | EFAULT | HOST sockopt_errors |
| optlen -1 / optlen 2 | EINVAL / 0 with *optlen = 2 (short copy) | HOST sockopt_errors |
| **SO_PEERCRED** | 0, len 12, pid/uid/gid = the process that called socketpair(); both ends, stream and dgram; unchanged after the peer closed and after fork (creds are taken at creation) | HOST sockopt_peercred, ...survives_peer_close, ...forked_peer_pid |

## 6. SCM_RIGHTS
| Case | Linux result | Tag / probe | Stage 1 |
|---|---|---|---|
| pass a pipe end | NEW fd number; same open file (data written to the pipe is read via the received fd); closing the original leaves the received fd usable | HOST scm_pass_pipe | EXACT |
| pass a regular file | one open file description: offset shared with the original | HOST scm_pass_file_shares_offset | EXACT |
| received fd flags | no FD_CLOEXEC even if the sender's had it; MSG_CMSG_CLOEXEC sets it; O_NONBLOCK is per description (shared) | HOST scm_received_fd_flags | EXACT |
| several fds, one cmsg | all delivered, order preserved | HOST scm_multiple_fds_one_message | EXACT |
| **254 fds** | **EINVAL**, nothing queued. Exactly 253 (SCM_MAX_FD) OK and all received | HOST scm_max_fd_limit | EXACT (cap may be lower in stage 1; then EINVAL at the lower cap and document it) |
| zero-byte stream send with fds | returns 0, **fds NOT delivered**, nothing queued | HOST scm_zero_payload_with_fds | EXACT |
| zero-byte DGRAM send with fds | returns 0, receiver gets an empty datagram (recv 0) carrying the fd | HOST scm_zero_payload_with_fds | EXACT |
| 1-byte stream send with fds | fds attach to that byte; a larger recv stops after that byte (no merge with later bytes); a no-control recv gets the data, fds closed, MSG_CTRUNC; plain read() drops them silently | HOST scm_stream_fds_do_not_merge_with_next_bytes | EXACT |
| **control buffer too small** | as many fds as fit installed (2 of 3), MSG_CTRUNC, the rest CLOSED, message consumed. controllen 0 or < header: none installed, MSG_CTRUNC, data still delivered | HOST scm_ctrunc_small_buffer | EXACT |
| **fd table nearly full (RLIMIT_NOFILE)** | **never EMFILE**: data delivered, as many fds as there are free slots installed (1 of 3), MSG_CTRUNC, rest closed, message CONSUMED. Zero free slots: data returned (1), 0 fds, MSG_CTRUNC, consumed, retry EAGAIN. Same on stream and dgram | HOST emfile_recv_stream, emfile_recv_dgram, emfile_recv_no_slot_at_all | EXACT |
| receiver closed with fds in flight | the in-flight fd is released: no leaked writer on a passed pipe; send to an already closed peer: EPIPE and the fd is not consumed | HOST scm_receiver_closed_with_fds_in_flight, scm_send_to_closed_peer | EXACT |
| pass the socket itself / cycle | own end over own pair works; cycle A over B and B over A then close all: no hang, no leaked descriptor (kernel GC) | HOST scm_pass_socket_itself, scm_cycle_close_all | needs an equivalent of GC or a cycle rule: stage 1 must not leak the sockets forever. DEV allowed: EINVAL when the passed socket is one of the pair itself, documented |
| depth-64 chain (each socket carries the next) closed from outside | no crash, no hang, no leaked descriptor | HOST scm_deep_chain_closed_from_outside | EXACT; Linux limits nesting (unix max in-flight depth), host did not hit it at 64 |
| bad fd in list (-1, closed, one good + one bad) | EBADF, whole send fails, no payload byte queued | HOST scm_bad_fd | EXACT |
| malformed cmsg | cmsg_len < header, running past controllen, unknown type at SOL_SOCKET: EINVAL; bad control pointer EFAULT; nothing queued. **Leniencies:** data size not a multiple of 4 is rounded DOWN (1 fd sent); unknown cmsg level is silently ignored | HOST scm_malformed_cmsg | EXACT for the EINVAL rows; **DEV propose: reject the lenient two with EINVAL** |
| dgram with fds, payload truncated | payload truncated (MSG_TRUNC), fds still delivered, no CTRUNC | HOST scm_dgram_rights_and_truncated_payload | EXACT |
| MSG_PEEK of a datagram with fds | installs a copy of the fd; a later real recv still gets it | HOST msg_peek_on_dgram_does_not_consume_cmsg | **propose CUT peek with fds** (MSG_PEEK optional in stage 1) |

## 7. sendmsg / recvmsg iovec edge cases
| Case | Linux result | Tag / probe |
|---|---|---|
| scatter/gather, empty iov entries | stream: one stream; dgram: all iovecs form ONE datagram | HOST iov_scatter_gather_stream, iov_gather_dgram_one_message |
| iovlen 0 | send 0 (dgram: queues an EMPTY datagram), recv returns 0 without consuming | HOST iov_count_zero |
| iovlen 1025 (> UIO_MAXIOV) | EMSGSIZE | HOST iov_limits |
| one iov_len = (size_t)-1 | EINVAL | HOST iov_limits |
| iov_len 2^63-1 over a small valid buffer | EFAULT (length clamped, span faults) | HOST iov_limits (loose: EFAULT/EINVAL/EMSGSIZE/ok accepted) |
| total of two huge lengths | sendmsg EFAULT, recvmsg EFAULT (iovec checked before the empty queue) | HOST iov_total_length_overflow |
| NULL / bad msghdr, bad iov array, bad iov_base | EFAULT; stream untouched; on an empty queue recvmsg with a bad iov returns EAGAIN | HOST iov_bad_pointers |
| recvmsg bad buffer with data pending | EFAULT and the data is NOT lost | HOST iov_bad_pointers_with_data_pending |
| msg_flags / msg_controllen outputs | msg_flags overwritten (0 normally), controllen 0 when no control received | HOST msg_flags_output_cleared |
| MSG_OOB on AF_UNIX stream | accepted by host 7.2 (since 5.15); older kernels EOPNOTSUPP | HOST msg_oob_on_unix_stream_probe | **propose CUT: EOPNOTSUPP** |

## 8. NOT COVERED (read this before treating the 82 tests as complete)
- Blocking `recv`/`send` with NO timeout (would hang the test); only SO_RCVTIMEO and poll/DONTWAIT forms are probed.
- The default SIGPIPE action (process termination); only EPIPE with the signal ignored or MSG_NOSIGNAL.
- `socketpair` EMFILE/ENFILE: SPEC-ONLY, never run.
- Everything in the list below, and anything that needs fork + exec of descriptors (close-on-exec actually closing).
- No test has run on Axiovarn; all 82 are HOST-ORACLE only.

## 8b. Not probed, and why
- Blocking recv/send with no timeout: would hang the test. Covered by SO_RCVTIMEO and poll where meaningful.
- SIGPIPE default action: needs a dying process; kept off-host to avoid core dumps (SIGPIPE does not dump core but a lone probe adds nothing over MSG_NOSIGNAL/ignored).
- SCM_CREDENTIALS, SO_PASSCRED, SOCK_SEQPACKET semantics beyond basic boundaries, named/abstract AF_UNIX, MSG_WAITALL, MSG_ERRQUEUE: out of stage 1.
- Unix GC limits and `ulimit -n` interplay for SCM_MAX_FD: only SCM_MAX_FD itself is probed.
- socketpair EMFILE/ENFILE: SPEC-ONLY.

## 9. Reproduce
`bash userspace/tests/syscall-compat/framework/run-host.sh userspace/tests/syscall-compat/socket/socket.c`
(logs under `~/.cache/axiovarn/syscall-compat/logs/`). Informational `# ` lines in the log carry the SO_SNDBUF
default and the EMFILE probe values.

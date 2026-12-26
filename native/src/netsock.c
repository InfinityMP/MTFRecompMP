// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 the MTFRecompMP contributors. Part of MTFRecompMP: https://github.com/InfinityMP/MTFRecompMP
// Built on NobodyPlaysLonelyNow by anarqz, https://github.com/InfinityMP/NobodyPlaysLonelyNow (AGPL-3.0-or-later + ADDITIONAL-TERMS.md)
// Host IPv4 sockets, EventFd, GetAddrInfo, sysctl (getifaddrs), and nn::nifm overrides for MTFRecompMP.
//
// - Wraps blocking waits in mtfmp_core_away() / mtfmp_core_back() so the 6 virtual guest cores are never starved.
// - Calls mtfmp_mem_thaw() before writing into guest receive buffers (lazy heap & write-watch compatibility).
// - Coexists with mtf-recompiled's stock nn::ldn / EventFd descriptors: our FDs live in [256, 512), while unknown
//   descriptors and dormant nn::nifm queries delegate cleanly to stock overrides when present.
#include "mod.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
typedef SOCKET HSock;
typedef WSAPOLLFD HPoll;
typedef int HLen;
#define H_NONE INVALID_SOCKET
#define H_POLLIN POLLRDNORM
#define H_POLLOUT POLLWRNORM
static int h_err(void) { return WSAGetLastError(); }
static void h_close(HSock s) { closesocket(s); }
static int h_poll_now(HPoll *p, size_t n, int ms) { return WSAPoll(p, (ULONG)n, ms); }
static void h_sleep_now(int ms) { Sleep((DWORD)ms); }
static void h_nonblock(HSock s, int on) {
    u_long v = on ? 1 : 0;
    ioctlsocket(s, FIONBIO, &v);
}
#ifndef SIO_UDP_CONNRESET
#define SIO_UDP_CONNRESET _WSAIOW(IOC_VENDOR, 12)
#endif
#define H_NOSIGNAL 0
#else
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>
typedef int HSock;
typedef struct pollfd HPoll;
typedef socklen_t HLen;
#define H_NONE (-1)
#define H_POLLIN POLLIN
#define H_POLLOUT POLLOUT
static int h_err(void) { return errno; }
static void h_close(HSock s) { close(s); }
static int h_poll_now(HPoll *p, size_t n, int ms) { return poll(p, (nfds_t)n, ms); }
static void h_sleep_now(int ms) {
    struct timespec t = {ms / 1000, (ms % 1000) * 1000000L};
    nanosleep(&t, NULL);
}
static void h_nonblock(HSock s, int on) {
    int fl = fcntl(s, F_GETFL, 0);
    if (fl >= 0) fcntl(s, F_SETFL, on ? (fl | O_NONBLOCK) : (fl & ~O_NONBLOCK));
}
#define H_NOSIGNAL MSG_NOSIGNAL
#endif

static int h_poll(HPoll *p, size_t n, int ms) {
    if (!ms) return h_poll_now(p, n, 0);
    int away = mtfmp_core_away();
    int r = h_poll_now(p, n, ms);
    mtfmp_core_back(&away);
    return r;
}

static void h_sleep(int ms) {
    int away = mtfmp_core_away();
    h_sleep_now(ms);
    mtfmp_core_back(&away);
}

// ---- Horizon / Linux ABI numbers
enum {
    G_EINTR = 4, G_EBADF = 9, G_EAGAIN = 11, G_ENOMEM = 12, G_EFAULT = 14, G_EINVAL = 22, G_EMFILE = 24, G_EPIPE = 32,
    G_EMSGSIZE = 90, G_EPROTONOSUPPORT = 93, G_EOPNOTSUPP = 95, G_EAFNOSUPPORT = 97, G_EADDRINUSE = 98,
    G_EADDRNOTAVAIL = 99, G_ENETDOWN = 100, G_ENETUNREACH = 101, G_ECONNABORTED = 103, G_ECONNRESET = 104,
    G_ENOBUFS = 105, G_EISCONN = 106, G_ENOTCONN = 107, G_ESHUTDOWN = 108, G_ETIMEDOUT = 110, G_ECONNREFUSED = 111,
    G_EHOSTUNREACH = 113, G_EALREADY = 114, G_EINPROGRESS = 115,
};
enum { G_AF_INET = 2, G_AF_INET6 = 28, G_O_NONBLOCK = 0x800, G_O_NONBLOCK_BSD = 4 };
enum { G_MSG_PEEK = 2, G_MSG_WAITALL = 0x40, G_MSG_DONTWAIT = 0x80 };
enum { G_POLLIN = 1, G_POLLOUT = 4, G_POLLERR = 8, G_POLLHUP = 0x10, G_POLLNVAL = 0x20, G_POLLRDNORM = 0x40, G_POLLWRNORM = 0x100 };
enum { G_EAI_AGAIN = 2, G_EAI_FAIL = 4, G_EAI_FAMILY = 5, G_EAI_MEMORY = 6, G_EAI_NONAME = 8, G_EAI_SERVICE = 9, G_EAI_SOCKTYPE = 10 };

static int game_errno(int e) {
#ifdef _WIN32
    switch (e) {
    case WSAEWOULDBLOCK:    return G_EAGAIN;
    case WSAEINPROGRESS:    return G_EINPROGRESS;
    case WSAEALREADY:       return G_EALREADY;
    case WSAEMSGSIZE:       return G_EMSGSIZE;
    case WSAEADDRINUSE:     return G_EADDRINUSE;
    case WSAEADDRNOTAVAIL:  return G_EADDRNOTAVAIL;
    case WSAENETDOWN:       return G_ENETDOWN;
    case WSAENETUNREACH:    return G_ENETUNREACH;
    case WSAECONNABORTED:   return G_ECONNABORTED;
    case WSAECONNRESET:     return G_ECONNRESET;
    case WSAENOBUFS:        return G_ENOBUFS;
    case WSAEISCONN:        return G_EISCONN;
    case WSAENOTCONN:       return G_ENOTCONN;
    case WSAESHUTDOWN:      return G_ESHUTDOWN;
    case WSAETIMEDOUT:      return G_ETIMEDOUT;
    case WSAECONNREFUSED:   return G_ECONNREFUSED;
    case WSAEHOSTUNREACH:   return G_EHOSTUNREACH;
    case WSAEINTR:          return G_EINTR;
    case WSAEMFILE:         return G_EMFILE;
    case WSAEAFNOSUPPORT:   return G_EAFNOSUPPORT;
    case WSAEPROTONOSUPPORT:return G_EPROTONOSUPPORT;
    case WSAEOPNOTSUPP:     return G_EOPNOTSUPP;
    case WSAEFAULT:         return G_EFAULT;
    case WSAENOTSOCK:
    case WSAEBADF:          return G_EBADF;
    default:                return G_EINVAL;
    }
#else
    switch (e) {
    case EAGAIN:          return G_EAGAIN;
    case EINPROGRESS:     return G_EINPROGRESS;
    case EALREADY:        return G_EALREADY;
    case EMSGSIZE:        return G_EMSGSIZE;
    case EADDRINUSE:      return G_EADDRINUSE;
    case EADDRNOTAVAIL:   return G_EADDRNOTAVAIL;
    case ENETDOWN:        return G_ENETDOWN;
    case ENETUNREACH:     return G_ENETUNREACH;
    case ECONNABORTED:    return G_ECONNABORTED;
    case ECONNRESET:      return G_ECONNRESET;
    case ENOBUFS:         return G_ENOBUFS;
    case EISCONN:         return G_EISCONN;
    case ENOTCONN:        return G_ENOTCONN;
    case ESHUTDOWN:       return G_ESHUTDOWN;
    case ETIMEDOUT:       return G_ETIMEDOUT;
    case ECONNREFUSED:    return G_ECONNREFUSED;
    case EHOSTUNREACH:    return G_EHOSTUNREACH;
    case EPIPE:           return G_EPIPE;
    case EINTR:           return G_EINTR;
    case EMFILE:          return G_EMFILE;
    case EAFNOSUPPORT:    return G_EAFNOSUPPORT;
    case EPROTONOSUPPORT: return G_EPROTONOSUPPORT;
    case EOPNOTSUPP:      return G_EOPNOTSUPP;
    case EFAULT:          return G_EFAULT;
    case EBADF:
    case ENOTSOCK:        return G_EBADF;
    default:              return G_EINVAL;
    }
#endif
}

static _Thread_local int t_errno;
static uint64_t g_errno_loc_fn;
static uint64_t g_malloc_fn;
static uint64_t g_free_fn;
static atomic_int g_resolved;

static void resolve_crt(void) {
    if (atomic_exchange(&g_resolved, 1)) return;
    g_errno_loc_fn = mtfmp_sym("__errno_location");
    g_malloc_fn = mtfmp_sym("malloc");
    g_free_fn = mtfmp_sym("free");
}

static void set_errno(MtfCpu *c, int e) {
    t_errno = e;
    resolve_crt();
    uint64_t loc = g_errno_loc_fn ? g_api->call(c, g_errno_loc_fn, 0) : 0;
    if (loc) {
        mtfmp_mem_thaw(loc, sizeof(int));
        *(int *)mtf_guest_ptr(loc) = e;
    }
}

static void fail(MtfCpu *c, int e) {
    set_errno(c, e);
    ret_x(c, (uint64_t)(int64_t)-1);
}

static void fail_host(MtfCpu *c) { fail(c, game_errno(h_err())); }

static int delegate_stock(MtfCpu *c, const char *sym) {
    if (g_api && MTF_PLUGIN_HAS(g_api, stock) && g_api->stock) {
        MtfGuestFn fn = g_api->stock(sym);
        if (fn) {
            fn(c);
            return 1;
        }
    }
    return 0;
}

// ---- Descriptors [FD_BASE, FD_BASE + FD_SLOTS)
enum { FD_BASE = 256, FD_SLOTS = 256, OPT_SLOTS = 8, LO_SLOTS = 4 };
enum { K_FREE = 0, K_SOCK, K_EVENT };

typedef struct {
    int kind;
    HSock s;
    int type;
    int nonblock;
    int fl;
    uint64_t counter;
    int semaphore;
    struct { int level, opt, val, used; } opts[OPT_SLOTS];
    uint32_t local;
    struct { uint32_t ip; uint16_t port; } lo[LO_SLOTS];
} Fd;

static Fd g_fds[FD_SLOTS];
static atomic_flag g_lock = ATOMIC_FLAG_INIT;
static void lock(void) { while (atomic_flag_test_and_set(&g_lock)) {} }
static void unlock(void) { atomic_flag_clear(&g_lock); }

static int fd_mine(int fd) {
    if (fd < FD_BASE || fd >= FD_BASE + FD_SLOTS) return 0;
    lock();
    int k = g_fds[fd - FD_BASE].kind;
    unlock();
    return k != K_FREE;
}

static int fd_get(int fd, Fd *out) {
    if (fd < FD_BASE || fd >= FD_BASE + FD_SLOTS) return 0;
    lock();
    *out = g_fds[fd - FD_BASE];
    unlock();
    return out->kind != K_FREE;
}

static int fd_new(int kind, HSock s, int type, int nonblock) {
    lock();
    for (int i = 0; i < FD_SLOTS; i++) {
        if (g_fds[i].kind == K_FREE) {
            memset(&g_fds[i], 0, sizeof g_fds[i]);
            g_fds[i].kind = kind;
            g_fds[i].s = s;
            g_fds[i].type = type;
            g_fds[i].nonblock = nonblock;
            unlock();
            return FD_BASE + i;
        }
    }
    unlock();
    return -1;
}

// ---- Addresses (BSD sockaddr_in: len, family, port BE, addr)
static int sa_host(const uint8_t *g, uint64_t len, struct sockaddr_in *h) {
    if (!g || len < 8 || !(g[1] == G_AF_INET || (g[0] == G_AF_INET && g[1] == 0))) return 0;
    memset(h, 0, sizeof *h);
    h->sin_family = AF_INET;
    memcpy(&h->sin_port, g + 2, 2);
    memcpy(&h->sin_addr, g + 4, 4);
    return 1;
}

static void sa_game(const struct sockaddr_in *h, uint64_t dst_va, uint8_t *out, uint32_t *len) {
    uint8_t g[16] = {16, G_AF_INET};
    memcpy(g + 2, &h->sin_port, 2);
    memcpy(g + 4, &h->sin_addr, 4);
    if (out && len) {
        size_t n = *len < 16 ? *len : 16;
        if (dst_va) mtfmp_mem_thaw(dst_va, n);
        memcpy(out, g, n);
    }
    if (len) *len = 16;
}

static void sa_text(char *out, size_t cap, const struct sockaddr_in *h) {
    const uint8_t *a = (const uint8_t *)&h->sin_addr;
    snprintf(out, cap, "%u.%u.%u.%u:%u", a[0], a[1], a[2], a[3], (unsigned)ntohs(h->sin_port));
}

// ---- Sockets
static void ov_socket(MtfCpu *c) {
    int family = (int)arg_x(c, 0), type = (int)arg_x(c, 1), proto = (int)arg_x(c, 2);
    if (family != G_AF_INET) {
        fail(c, G_EAFNOSUPPORT);
        return;
    }
    int kind = type & 0xf;
    int nonblock = (type & (0x20000000 | G_O_NONBLOCK)) != 0;
    if (kind != 1 && kind != 2) {
        fail(c, G_EPROTONOSUPPORT);
        return;
    }
    HSock s = socket(AF_INET, kind == 2 ? SOCK_DGRAM : SOCK_STREAM, kind == 2 ? IPPROTO_UDP : IPPROTO_TCP);
    if (s == H_NONE) {
        fail_host(c);
        return;
    }
#ifdef _WIN32
    if (kind == 2) {
        BOOL off = FALSE;
        DWORD got = 0;
        WSAIoctl(s, SIO_UDP_CONNRESET, &off, sizeof off, NULL, 0, &got, NULL, NULL);
    }
#endif
    if (nonblock) h_nonblock(s, 1);
    int fd = fd_new(K_SOCK, s, kind, nonblock);
    if (fd < 0) {
        h_close(s);
        fail(c, G_EMFILE);
        return;
    }
    if (g_cfg.verbose) {
        mod_trace("net: socket(%s%s, proto=%d) -> fd %d",
                  kind == 2 ? "udp" : "tcp", nonblock ? ", nonblock" : "", proto, fd);
    }
    ret_x(c, (uint64_t)fd);
}

static void close_fd(MtfCpu *c, int fd) {
    HSock s = H_NONE;
    lock();
    Fd *f = &g_fds[fd - FD_BASE];
    if (f->kind != K_FREE) {
        s = f->s;
        f->kind = K_FREE;
    }
    unlock();
    if (s == H_NONE) {
        fail(c, G_EBADF);
        return;
    }
    h_close(s);
    if (g_cfg.verbose) mod_trace("net: close fd %d", fd);
    ret_x(c, 0);
}

static void ov_close_common(MtfCpu *c, const char *stock_sym) {
    int fd = (int)arg_x(c, 0);
    if (fd_mine(fd)) {
        close_fd(c, fd);
        return;
    }
    if (stock_sym && delegate_stock(c, stock_sym)) return;
    fail(c, G_EBADF);
}
static void ov_close(MtfCpu *c) { ov_close_common(c, NULL); }
static void ov_nn_close(MtfCpu *c) { ov_close_common(c, "_ZN2nn6socket5CloseEi"); }
static void ov_libc_close(MtfCpu *c) {
    if (fd_mine((int)arg_x(c, 0))) close_fd(c, (int)arg_x(c, 0));
    else ret_x(c, g_api->call_original(c));
}

static void local_tcp(const Fd *f, struct sockaddr_in *a) {
    if (f->type == 1 && a->sin_addr.s_addr == 0) a->sin_addr.s_addr = htonl(0x7f000001);
}

static void ov_bind(MtfCpu *c) {
    int fd = (int)arg_x(c, 0);
    if (!fd_mine(fd)) {
        if (delegate_stock(c, "_ZN2nn6socket4BindEiPK8sockaddrj")) return;
        fail(c, G_EBADF);
        return;
    }
    Fd f;
    struct sockaddr_in a;
    if (!fd_get(fd, &f)) { fail(c, G_EBADF); return; }
    if (!sa_host(arg_p(c, 1), arg_x(c, 2), &a)) { fail(c, G_EAFNOSUPPORT); return; }
    local_tcp(&f, &a);
    if (bind(f.s, (const struct sockaddr *)&a, sizeof a) != 0) {
        fail_host(c);
        return;
    }
    if (f.type == 2 && f.kind == K_SOCK && a.sin_addr.s_addr && *(const uint8_t *)&a.sin_addr != 127) {
        lock();
        g_fds[fd - FD_BASE].local = a.sin_addr.s_addr;
        unlock();
    }
    ret_x(c, 0);
}

static void ov_connect(MtfCpu *c) {
    Fd f;
    struct sockaddr_in a;
    int fd = (int)arg_x(c, 0);
    if (!fd_get(fd, &f)) { fail(c, G_EBADF); return; }
    if (!sa_host(arg_p(c, 1), arg_x(c, 2), &a)) { fail(c, G_EAFNOSUPPORT); return; }
    local_tcp(&f, &a);
    char text[32];
    sa_text(text, sizeof text, &a);
    int away = f.nonblock ? 0 : mtfmp_core_away();
    int failed = connect(f.s, (const struct sockaddr *)&a, sizeof a) != 0;
    int he = failed ? h_err() : 0;
    mtfmp_core_back(&away);
    if (failed) {
        int e = game_errno(he);
#ifdef _WIN32
        if (e == G_EAGAIN) e = G_EINPROGRESS;
#endif
        mod_trace("net: connect fd %d -> %s (errno %d)", fd, text, e);
        fail(c, e);
        return;
    }
    mod_trace("net: connect fd %d -> %s (ok)", fd, text);
    ret_x(c, 0);
}

static void ov_listen(MtfCpu *c) {
    Fd f;
    if (!fd_get((int)arg_x(c, 0), &f)) { fail(c, G_EBADF); return; }
    if (listen(f.s, (int)arg_x(c, 1)) != 0) { fail_host(c); return; }
    ret_x(c, 0);
}

static void ov_accept(MtfCpu *c) {
    Fd f;
    uint8_t *out = arg_p(c, 1);
    uint32_t *len = arg_p(c, 2);
    if (!fd_get((int)arg_x(c, 0), &f)) { fail(c, G_EBADF); return; }
    struct sockaddr_in a;
    HLen alen = sizeof a;
    memset(&a, 0, sizeof a);
    int away = f.nonblock ? 0 : mtfmp_core_away();
    HSock s = accept(f.s, (struct sockaddr *)&a, &alen);
    int he = s == H_NONE ? h_err() : 0;
    mtfmp_core_back(&away);
    if (s == H_NONE) { fail(c, game_errno(he)); return; }
    h_nonblock(s, 0);
    int fd = fd_new(K_SOCK, s, 1, 0);
    if (fd < 0) { h_close(s); fail(c, G_EMFILE); return; }
    sa_game(&a, arg_x(c, 1), out, len);
    ret_x(c, (uint64_t)fd);
}

static void name_common(MtfCpu *c, int peer) {
    Fd f;
    uint8_t *out = arg_p(c, 1);
    uint32_t *len = arg_p(c, 2);
    if (!fd_get((int)arg_x(c, 0), &f)) { fail(c, G_EBADF); return; }
    struct sockaddr_in a;
    HLen alen = sizeof a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    int r = peer ? getpeername(f.s, (struct sockaddr *)&a, &alen)
                 : getsockname(f.s, (struct sockaddr *)&a, &alen);
    if (r != 0) {
#ifdef _WIN32
        if (!peer && h_err() == WSAEINVAL) {
            sa_game(&a, arg_x(c, 1), out, len);
            ret_x(c, 0);
            return;
        }
#endif
        fail_host(c);
        return;
    }
    sa_game(&a, arg_x(c, 1), out, len);
    ret_x(c, 0);
}
static void ov_getsockname(MtfCpu *c) { name_common(c, 0); }
static void ov_getpeername(MtfCpu *c) { name_common(c, 1); }

static void ov_shutdown(MtfCpu *c) {
    int fd = (int)arg_x(c, 0);
    if (!fd_mine(fd)) {
        if (delegate_stock(c, "_ZN2nn6socket8ShutdownEii")) return;
        fail(c, G_EBADF);
        return;
    }
    Fd f;
    if (!fd_get(fd, &f)) { fail(c, G_EBADF); return; }
    if (shutdown(f.s, (int)arg_x(c, 1)) != 0) { fail_host(c); return; }
    ret_x(c, 0);
}

// ---- EventFd (loopback UDP datagram semaphore/counter for gRPC & Poll)
static void ov_eventfd(MtfCpu *c) {
    uint64_t initial = arg_x(c, 0);
    int flags = (int)arg_x(c, 1);
    HSock s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    struct sockaddr_in a;
    HLen alen = sizeof a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(0x7f000001);
    if (s == H_NONE || bind(s, (const struct sockaddr *)&a, sizeof a) != 0 ||
        getsockname(s, (struct sockaddr *)&a, &alen) != 0 ||
        connect(s, (const struct sockaddr *)&a, sizeof a) != 0) {
        int e = game_errno(h_err());
        if (s != H_NONE) h_close(s);
        fail(c, e);
        return;
    }
    h_nonblock(s, 1);
    int fd = fd_new(K_EVENT, s, 2, (flags & (G_O_NONBLOCK | G_O_NONBLOCK_BSD)) != 0);
    if (fd < 0) {
        h_close(s);
        fail(c, G_EMFILE);
        return;
    }
    lock();
    g_fds[fd - FD_BASE].counter = initial;
    g_fds[fd - FD_BASE].semaphore = flags & 1;
    if (initial) send(s, "e", 1, 0);
    unlock();
    ret_x(c, (uint64_t)fd);
}

static int event_write(int fd, uint64_t add) {
    lock();
    Fd *f = &g_fds[fd - FD_BASE];
    if (f->kind != K_EVENT) {
        unlock();
        return G_EBADF;
    }
    uint64_t was = f->counter;
    f->counter = was + add < was ? UINT64_MAX - 1 : was + add;
    if (!was && f->counter) send(f->s, "e", 1, 0);
    unlock();
    return 0;
}

static int event_read(int fd, uint64_t *out) {
    for (;;) {
        lock();
        Fd *f = &g_fds[fd - FD_BASE];
        if (f->kind != K_EVENT) {
            unlock();
            return G_EBADF;
        }
        HSock s = f->s;
        int nonblock = f->nonblock;
        if (f->counter) {
            *out = f->semaphore ? 1 : f->counter;
            f->counter -= *out;
            if (!f->counter) {
                char b[4];
                recv(s, b, sizeof b, 0);
            }
            unlock();
            return 0;
        }
        unlock();
        if (nonblock) return G_EAGAIN;
        HPoll p = {0};
        p.fd = s;
        p.events = H_POLLIN;
        h_poll(&p, 1, 100);
    }
}

static void ov_eventfd_read(MtfCpu *c) {
    int fd = (int)arg_x(c, 0);
    if (!fd_mine(fd)) {
        if (delegate_stock(c, "_ZN2nn6socket11EventFdReadEiPm")) return;
        fail(c, G_EBADF);
        return;
    }
    uint64_t out_va = arg_x(c, 1);
    uint64_t *out = arg_p(c, 1), v = 0;
    int e = event_read(fd, &v);
    if (e) { fail(c, e); return; }
    if (out) {
        mtfmp_mem_thaw(out_va, sizeof v);
        *out = v;
    }
    ret_x(c, 0);
}

static void ov_eventfd_write(MtfCpu *c) {
    int fd = (int)arg_x(c, 0);
    if (!fd_mine(fd)) {
        if (delegate_stock(c, "_ZN2nn6socket12EventFdWriteEim")) return;
        fail(c, G_EBADF);
        return;
    }
    int e = event_write(fd, arg_x(c, 1));
    if (e) { fail(c, e); return; }
    ret_x(c, 0);
}

// ---- Data I/O
static int ready_now(HSock s, short events) {
    HPoll p = {0};
    p.fd = s;
    p.events = events;
    return h_poll(&p, 1, 0) > 0;
}

static int io_len(uint64_t len) { return len > 0x7fffffffu ? 0x7fffffff : (int)len; }

static int64_t do_recv(const Fd *f, void *buf, uint64_t len, int flags, struct sockaddr_in *from, int *got_from, int *err) {
    int hf = (flags & G_MSG_PEEK ? MSG_PEEK : 0) | (flags & G_MSG_WAITALL ? MSG_WAITALL : 0);
    if ((flags & G_MSG_DONTWAIT) && !f->nonblock && !ready_now(f->s, H_POLLIN)) {
        *err = G_EAGAIN;
        return -1;
    }
    HLen alen = sizeof *from;
    memset(from, 0, sizeof *from);
    int away = f->nonblock ? 0 : mtfmp_core_away();
    int n = (int)recvfrom(f->s, (char *)buf, io_len(len), hf, (struct sockaddr *)from, &alen);
    int he = n < 0 ? h_err() : 0;
    mtfmp_core_back(&away);
    *got_from = n >= 0 && alen >= (HLen)sizeof *from && from->sin_family == AF_INET;
    if (n < 0) {
#ifdef _WIN32
        if (he == WSAEMSGSIZE) {
            *got_from = from->sin_family == AF_INET;
            return io_len(len);
        }
#endif
        *err = game_errno(he);
        return -1;
    }
    return n;
}

static int64_t do_send(const Fd *f, const void *buf, uint64_t len, int flags, const struct sockaddr_in *to, int *err) {
    if ((flags & G_MSG_DONTWAIT) && !f->nonblock && !ready_now(f->s, H_POLLOUT)) {
        *err = G_EAGAIN;
        return -1;
    }
    int away = f->nonblock ? 0 : mtfmp_core_away();
    int n = to ? (int)sendto(f->s, (const char *)buf, io_len(len), H_NOSIGNAL, (const struct sockaddr *)to, sizeof *to)
               : (int)send(f->s, (const char *)buf, io_len(len), H_NOSIGNAL);
    int he = n < 0 ? h_err() : 0;
    mtfmp_core_back(&away);
    if (n < 0) {
        *err = game_errno(he);
        return -1;
    }
    return n;
}

static void udp_out(int fd, const Fd *f, struct sockaddr_in *to) {
    if (f->kind != K_SOCK || f->type != 2 || !f->local || *(const uint8_t *)&to->sin_addr != 127) return;
    uint32_t ip = to->sin_addr.s_addr;
    int known = 0;
    for (int i = 0; i < LO_SLOTS; i++) known |= (f->lo[i].ip == ip && f->lo[i].port == to->sin_port);
    if (!known) {
        static atomic_uint next;
        lock();
        Fd *g = &g_fds[fd - FD_BASE];
        int slot = -1;
        for (int i = 0; i < LO_SLOTS && slot < 0; i++) {
            if (!g->lo[i].ip) slot = i;
        }
        if (slot < 0) slot = (int)(atomic_fetch_add(&next, 1) % LO_SLOTS);
        if (g->kind == K_SOCK) {
            g->lo[slot].ip = ip;
            g->lo[slot].port = to->sin_port;
        }
        unlock();
    }
    to->sin_addr.s_addr = f->local;
}

static void udp_in(const Fd *f, struct sockaddr_in *from) {
    if (f->kind != K_SOCK || f->type != 2 || !f->local || from->sin_addr.s_addr != f->local) return;
    for (int i = 0; i < LO_SLOTS; i++) {
        if (f->lo[i].ip && f->lo[i].port == from->sin_port) {
            from->sin_addr.s_addr = f->lo[i].ip;
            return;
        }
    }
}

static int is_pia_nat_probe(const void *buf, uint64_t len) {
    if (!buf || len != 16) return 0;
    const uint8_t *b = (const uint8_t *)buf;
    return !b[0] && !b[1] && !b[2] && (b[3] == 0 || (b[3] >= 101 && b[3] <= 103));
}

static void recv_common(MtfCpu *c, int with_from, const char *stock_sym) {
    int fd = (int)arg_x(c, 0), err = 0, got = 0;
    if (!fd_mine(fd)) {
        if (stock_sym && delegate_stock(c, stock_sym)) return;
        fail(c, G_EBADF);
        return;
    }
    Fd f;
    if (!fd_get(fd, &f) || f.kind != K_SOCK) { fail(c, G_EBADF); return; }
    uint64_t buf_va = arg_x(c, 1), len = arg_x(c, 2);
    void *buf = arg_p(c, 1);
    int flags = (int)arg_x(c, 3);
    if (buf && len) mtfmp_mem_thaw(buf_va, (size_t)io_len(len));
    struct sockaddr_in a;
    int64_t n = do_recv(&f, buf, len, flags, &a, &got, &err);
    if (got) udp_in(&f, &a);
    if (n < 0) { fail(c, err); return; }
    if (n == 16 && f.type == 2 && got && buf) {
        const uint8_t *b = (const uint8_t *)buf;
        if (!b[0] && !b[1] && !b[2]) {
            char text[32];
            sa_text(text, sizeof text, &a);
            unsigned mapped_port = ((unsigned)b[6] << 8) | (unsigned)b[7];
            mod_trace("net: pia nat reply kind %u <- %s (mapped %u.%u.%u.%u:%u)",
                      (unsigned)b[3], text, b[8], b[9], b[10], b[11], mapped_port);
        }
    }
    if (with_from && arg_x(c, 4) && arg_x(c, 5)) {
        uint8_t *from = arg_p(c, 4);
        uint32_t *fromlen = arg_p(c, 5);
        mtfmp_mem_thaw(arg_x(c, 5), sizeof(uint32_t));
        if (got) sa_game(&a, arg_x(c, 4), from, fromlen);
        else *fromlen = 0;
    }
    ret_x(c, (uint64_t)n);
}

static void send_common(MtfCpu *c, int with_to, const char *stock_sym) {
    int fd = (int)arg_x(c, 0), err = 0;
    if (!fd_mine(fd)) {
        if (stock_sym && delegate_stock(c, stock_sym)) return;
        fail(c, G_EBADF);
        return;
    }
    Fd f;
    if (!fd_get(fd, &f) || f.kind != K_SOCK) { fail(c, G_EBADF); return; }
    struct sockaddr_in a;
    int has_to = with_to && arg_x(c, 4);
    if (has_to && !sa_host(arg_p(c, 4), arg_x(c, 5), &a)) { fail(c, G_EAFNOSUPPORT); return; }
    const void *buf = arg_p(c, 1);
    uint64_t len = arg_x(c, 2);
    int pia_probe = has_to && f.type == 2 && g_cfg.mode == MTFMP_ONLINE && is_pia_nat_probe(buf, len);
    if (pia_probe) a.sin_port = htons(g_cfg.nat_port ? g_cfg.nat_port : 10025);
    if (has_to) udp_out(fd, &f, &a);
    int64_t n = do_send(&f, buf, len, (int)arg_x(c, 3), has_to ? &a : NULL, &err);
    if (pia_probe) {
        char text[32];
        sa_text(text, sizeof text, &a);
        mod_trace("net: pia nat probe kind %u -> %s (fd %d, sent %lld, err %d)",
                  (unsigned)((const uint8_t *)buf)[3], text, fd, (long long)n, n < 0 ? err : 0);
    }
    if (n < 0) { fail(c, err); return; }
    ret_x(c, (uint64_t)n);
}

static void ov_recv(MtfCpu *c) { recv_common(c, 0, NULL); }
static void ov_recvfrom(MtfCpu *c) { recv_common(c, 1, "_ZN2nn6socket8RecvFromEiPvmNS0_7MsgFlagEPNS0_8SockAddrEPj"); }
static void ov_send(MtfCpu *c) { send_common(c, 0, NULL); }
static void ov_sendto(MtfCpu *c) { send_common(c, 1, "_ZN2nn6socket6SendToEiPKvmNS0_7MsgFlagEPKNS0_8SockAddrEj"); }

static void ov_read(MtfCpu *c) {
    Fd f;
    int fd = (int)arg_x(c, 0);
    if (!fd_get(fd, &f)) { fail(c, G_EBADF); return; }
    if (f.kind == K_EVENT) {
        uint64_t v = 0;
        int e = arg_x(c, 2) < 8 ? G_EINVAL : event_read(fd, &v);
        if (e) { fail(c, e); return; }
        mtfmp_mem_thaw(arg_x(c, 1), 8);
        memcpy(arg_p(c, 1), &v, 8);
        ret_x(c, 8);
        return;
    }
    c->x[3] = 0;
    recv_common(c, 0, NULL);
}

static void ov_write(MtfCpu *c) {
    Fd f;
    int fd = (int)arg_x(c, 0);
    if (!fd_get(fd, &f)) { fail(c, G_EBADF); return; }
    if (f.kind == K_EVENT) {
        uint64_t v = 0;
        if (arg_x(c, 2) < 8 || !arg_x(c, 1)) { fail(c, G_EINVAL); return; }
        memcpy(&v, arg_p(c, 1), 8);
        int e = event_write(fd, v);
        if (e) { fail(c, e); return; }
        ret_x(c, 8);
        return;
    }
    c->x[3] = 0;
    send_common(c, 0, NULL);
}

enum { MSG_MAX = 1 << 20 };
static uint64_t msg_total(const uint8_t *m, uint64_t *iov, int *n) {
    int32_t count = 0;
    memcpy(iov, m + 0x10, 8);
    memcpy(&count, m + 0x18, 4);
    *n = (*iov && count > 0) ? count : 0;
    uint64_t total = 0;
    for (int i = 0; i < *n; i++) {
        uint64_t len = 0;
        memcpy(&len, mtf_guest_ptr(*iov + 16 * (uint64_t)i + 8), 8);
        total += len;
    }
    return total > MSG_MAX ? MSG_MAX : total;
}

static void ov_sendmsg(MtfCpu *c) {
    Fd f;
    int fd = (int)arg_x(c, 0), flags = (int)arg_x(c, 2), n = 0, err = 0;
    const uint8_t *m = arg_p(c, 1);
    uint64_t iov = 0, name = 0;
    uint32_t namelen = 0;
    struct sockaddr_in a;
    if (!fd_get(fd, &f) || f.kind != K_SOCK) { fail(c, G_EBADF); return; }
    if (!m) { fail(c, G_EFAULT); return; }
    uint64_t total = msg_total(m, &iov, &n), at = 0;
    memcpy(&name, m, 8);
    memcpy(&namelen, m + 8, 4);
    int has_to = name && sa_host(mtf_guest_ptr(name), namelen, &a);
    if (has_to) udp_out(fd, &f, &a);
    uint8_t *buf = malloc(total ? (size_t)total : 1);
    if (!buf) { fail(c, G_ENOMEM); return; }
    for (int i = 0; i < n && at < total; i++) {
        uint64_t base = 0, len = 0;
        memcpy(&base, mtf_guest_ptr(iov + 16 * (uint64_t)i), 8);
        memcpy(&len, mtf_guest_ptr(iov + 16 * (uint64_t)i + 8), 8);
        if (len > total - at) len = total - at;
        if (len) memcpy(buf + at, mtf_guest_ptr(base), (size_t)len);
        at += len;
    }
    int64_t r = do_send(&f, buf, total, flags, has_to ? &a : NULL, &err);
    free(buf);
    if (r < 0) { fail(c, err); return; }
    ret_x(c, (uint64_t)r);
}

static void ov_recvmsg(MtfCpu *c) {
    Fd f;
    int fd = (int)arg_x(c, 0), flags = (int)arg_x(c, 2), n = 0, err = 0, got = 0;
    uint8_t *m = arg_p(c, 1);
    uint64_t iov = 0, name = 0;
    uint32_t namelen = 0;
    struct sockaddr_in a;
    if (!fd_get(fd, &f) || f.kind != K_SOCK) { fail(c, G_EBADF); return; }
    if (!m) { fail(c, G_EFAULT); return; }
    uint64_t total = msg_total(m, &iov, &n), at = 0;
    uint8_t *buf = malloc(total ? (size_t)total : 1);
    if (!buf) { fail(c, G_ENOMEM); return; }
    int64_t r = do_recv(&f, buf, total, flags, &a, &got, &err);
    if (got) udp_in(&f, &a);
    if (r < 0) {
        free(buf);
        fail(c, err);
        return;
    }
    for (int i = 0; i < n && at < (uint64_t)r; i++) {
        uint64_t base = 0, len = 0;
        memcpy(&base, mtf_guest_ptr(iov + 16 * (uint64_t)i), 8);
        memcpy(&len, mtf_guest_ptr(iov + 16 * (uint64_t)i + 8), 8);
        if (len > (uint64_t)r - at) len = (uint64_t)r - at;
        if (len) {
            mtfmp_mem_thaw(base, (size_t)len);
            memcpy(mtf_guest_ptr(base), buf + at, (size_t)len);
        }
        at += len;
    }
    free(buf);
    mtfmp_mem_thaw(arg_x(c, 1), 0x30);
    memcpy(&name, m, 8);
    memcpy(&namelen, m + 8, 4);
    if (name && got) sa_game(&a, name, mtf_guest_ptr(name), &namelen);
    else namelen = 0;
    memcpy(m + 8, &namelen, 4);
    memset(m + 0x28, 0, 8);
    ret_x(c, (uint64_t)r);
}

// ---- Poll / Select
typedef struct { int32_t fd; int16_t events, revents; } GPoll;

static short poll_host(int ev) {
    return (short)((ev & (G_POLLIN | G_POLLRDNORM) ? H_POLLIN : 0) |
                   (ev & (G_POLLOUT | G_POLLWRNORM) ? H_POLLOUT : 0));
}

static int16_t poll_game(int hev, int ev) {
    int r = 0;
    if (hev & H_POLLIN)  r |= (ev & (G_POLLIN | G_POLLRDNORM)) ? (ev & (G_POLLIN | G_POLLRDNORM)) : G_POLLIN;
    if (hev & H_POLLOUT) r |= (ev & (G_POLLOUT | G_POLLWRNORM)) ? (ev & (G_POLLOUT | G_POLLWRNORM)) : G_POLLOUT;
    if (hev & POLLERR)   r |= G_POLLERR;
    if (hev & POLLHUP)   r |= G_POLLHUP;
    if (hev & POLLNVAL)  r |= G_POLLNVAL;
    return (int16_t)r;
}

static int poll_run(GPoll *g, size_t n, int timeout, int *err) {
    HPoll stack[64];
    HPoll *h = n <= 64 ? stack : malloc(n * sizeof *h);
    int *which = malloc((n ? n : 1) * sizeof *which);
    int nh = 0, ready = 0;
    if (!h || !which) {
        if (h != stack) free(h);
        free(which);
        *err = G_ENOMEM;
        return -1;
    }
    for (size_t i = 0; i < n; i++) {
        Fd f;
        g[i].revents = 0;
        if (g[i].fd < 0) continue;
        if (!fd_get(g[i].fd, &f)) {
            g[i].revents = G_POLLNVAL;
            ready++;
            continue;
        }
        memset(&h[nh], 0, sizeof h[nh]);
        h[nh].fd = f.s;
        h[nh].events = poll_host(g[i].events);
        which[nh++] = (int)i;
    }
    if (ready) timeout = 0;
    int rc = 0;
    if (nh) rc = h_poll(h, (size_t)nh, timeout);
    else if (timeout) h_sleep(timeout < 0 || timeout > 1000 ? 1000 : timeout);
    if (rc < 0) {
        *err = game_errno(h_err());
        ready = -1;
    } else {
        for (int k = 0; k < nh; k++) {
            int16_t r = poll_game(h[k].revents, g[which[k]].events);
            g[which[k]].revents = r;
            if (r) ready++;
        }
    }
    if (h != stack) free(h);
    free(which);
    return ready;
}

static void ov_poll(MtfCpu *c) {
    GPoll *g = arg_p(c, 0);
    uint64_t n = arg_x(c, 1);
    int timeout = (int)(int32_t)arg_x(c, 2), err = 0;
    if (n > 4096 || (n && !g)) { fail(c, G_EINVAL); return; }
    if (n > 0) {
        int any_ours = 0;
        for (uint64_t i = 0; i < n; i++) {
            if (fd_mine(g[i].fd)) {
                any_ours = 1;
                break;
            }
        }
        if (!any_ours && delegate_stock(c, "_ZN2nn6socket4PollEP6pollfdmi")) return;
        mtfmp_mem_thaw(arg_x(c, 0), (size_t)n * sizeof(GPoll));
    }
    int r = poll_run(g, (size_t)n, timeout, &err);
    if (r < 0) { fail(c, err); return; }
    ret_x(c, (uint64_t)r);
}

static int set_has(const uint8_t *s, int fd) { return s && (s[fd >> 3] >> (fd & 7) & 1); }

static void ov_select(MtfCpu *c) {
    int nfds = (int)arg_x(c, 0), err = 0, n = 0;
    uint8_t *rs = arg_p(c, 1), *ws = arg_p(c, 2), *es = arg_p(c, 3);
    const int64_t *tv = arg_p(c, 4);
    if (nfds < 0 || nfds > 1024) { fail(c, G_EINVAL); return; }
    static _Thread_local GPoll g[FD_SLOTS];
    for (int fd = FD_BASE; fd < nfds && fd < FD_BASE + FD_SLOTS; fd++) {
        int ev = (set_has(rs, fd) ? G_POLLIN : 0) | (set_has(ws, fd) ? G_POLLOUT : 0);
        if (!ev && !set_has(es, fd)) continue;
        g[n].fd = fd;
        g[n].events = (int16_t)ev;
        g[n++].revents = 0;
    }
    int timeout = -1;
    if (tv) {
        int64_t ms = tv[0] * 1000 + (tv[1] + 999) / 1000;
        timeout = ms < 0 ? 0 : ms > 0x7fffffff ? 0x7fffffff : (int)ms;
    }
    int ready = poll_run(g, (size_t)n, timeout, &err);
    if (ready < 0) { fail(c, err); return; }
    size_t bytes = (size_t)(nfds + 7) / 8;
    if (rs) { mtfmp_mem_thaw(arg_x(c, 1), bytes); memset(rs, 0, bytes); }
    if (ws) { mtfmp_mem_thaw(arg_x(c, 2), bytes); memset(ws, 0, bytes); }
    if (es) { mtfmp_mem_thaw(arg_x(c, 3), bytes); memset(es, 0, bytes); }
    int bits = 0;
    for (int i = 0; i < n; i++) {
        int fd = g[i].fd, r = g[i].revents;
        if (rs && (g[i].events & G_POLLIN) && (r & (G_POLLIN | G_POLLHUP | G_POLLERR))) {
            rs[fd >> 3] |= (uint8_t)(1 << (fd & 7));
            bits++;
        }
        if (ws && (g[i].events & G_POLLOUT) && (r & (G_POLLOUT | G_POLLERR))) {
            ws[fd >> 3] |= (uint8_t)(1 << (fd & 7));
            bits++;
        }
    }
    ret_x(c, (uint64_t)bits);
}

// ---- fcntl & sockopts
static void ov_fcntl(MtfCpu *c) {
    int fd = (int)arg_x(c, 0), cmd = (int)arg_x(c, 1), arg = (int)arg_x(c, 2);
    if (fd < FD_BASE || fd >= FD_BASE + FD_SLOTS) { fail(c, G_EBADF); return; }
    lock();
    Fd *f = &g_fds[fd - FD_BASE];
    if (f->kind == K_FREE) {
        unlock();
        fail(c, G_EBADF);
        return;
    }
    int r = 0;
    if (cmd == 3) {
        r = f->fl | (f->nonblock ? G_O_NONBLOCK : 0);
    } else if (cmd == 4) {
        f->nonblock = (arg & (G_O_NONBLOCK | G_O_NONBLOCK_BSD)) != 0;
        f->fl = arg & ~(G_O_NONBLOCK | G_O_NONBLOCK_BSD);
        if (f->kind == K_SOCK) h_nonblock(f->s, f->nonblock);
    }
    unlock();
    ret_x(c, (uint64_t)(int64_t)r);
}

static int opt_host(int level, int opt, int stream, int *hl, int *ho) {
    (void)stream;
    if (level == 0xffff || level == 1) {
        *hl = SOL_SOCKET;
        if (level == 0xffff) {
            switch (opt) {
            case 0x8:    *ho = SO_KEEPALIVE; return 1;
            case 0x20:   *ho = SO_BROADCAST; return 1;
            case 0x1001: *ho = SO_SNDBUF;    return 1;
            case 0x1002: *ho = SO_RCVBUF;    return 1;
#ifndef _WIN32
            case 0x4:    if (stream) { *ho = SO_REUSEADDR; return 1; } return 0;
#endif
            default:     return 0;
            }
        }
        switch (opt) {
        case 9: *ho = SO_KEEPALIVE; return 1;
        case 6: *ho = SO_BROADCAST; return 1;
        case 7: *ho = SO_SNDBUF;    return 1;
        case 8: *ho = SO_RCVBUF;    return 1;
#ifndef _WIN32
        case 2: if (stream) { *ho = SO_REUSEADDR; return 1; } return 0;
#endif
        default: return 0;
        }
    }
    if (level == 6 && opt == 1) { *hl = IPPROTO_TCP; *ho = TCP_NODELAY; return 1; }
    if (level == 0 && opt == 4) { *hl = IPPROTO_IP;  *ho = IP_TTL;      return 1; }
    return 0;
}

static int is_so_error(int level, int opt) { return (level == 0xffff && opt == 0x1007) || (level == 1 && opt == 4); }
static int is_so_type(int level, int opt)  { return (level == 0xffff && opt == 0x1008) || (level == 1 && opt == 3); }

static void ov_setsockopt(MtfCpu *c) {
    int fd = (int)arg_x(c, 0), level = (int)arg_x(c, 1), opt = (int)arg_x(c, 2), hl = 0, ho = 0;
    if (!fd_mine(fd)) {
        if (delegate_stock(c, "_ZN2nn6socket10SetSockOptEiNS0_5LevelENS0_6OptionEPKvj")) return;
        fail(c, G_EBADF);
        return;
    }
    const void *v = arg_p(c, 3);
    uint64_t len = arg_x(c, 4);
    Fd f;
    if (!fd_get(fd, &f)) { fail(c, G_EBADF); return; }
    if (!v || len < sizeof(int)) { ret_x(c, 0); return; }
    int val = 0;
    memcpy(&val, v, sizeof val);
    if (len == sizeof(int) && f.kind == K_SOCK && opt_host(level, opt, f.type == 1, &hl, &ho))
        setsockopt(f.s, hl, ho, (const char *)&val, sizeof val);
    lock();
    Fd *g = &g_fds[fd - FD_BASE];
    int slot = -1;
    for (int i = 0; i < OPT_SLOTS; i++) {
        if (g->opts[i].used && g->opts[i].level == level && g->opts[i].opt == opt) { slot = i; break; }
        if (!g->opts[i].used && slot < 0) slot = i;
    }
    if (slot < 0) slot = opt & (OPT_SLOTS - 1);
    if (g->kind != K_FREE && len == sizeof(int)) {
        g->opts[slot].level = level;
        g->opts[slot].opt = opt;
        g->opts[slot].val = val;
        g->opts[slot].used = 1;
    }
    unlock();
    ret_x(c, 0);
}

static void ov_getsockopt(MtfCpu *c) {
    int fd = (int)arg_x(c, 0), level = (int)arg_x(c, 1), opt = (int)arg_x(c, 2), hl = 0, ho = 0, val = 0;
    void *v = arg_p(c, 3);
    uint32_t *len = arg_p(c, 4);
    Fd f;
    if (!fd_get(fd, &f)) { fail(c, G_EBADF); return; }
    if (!v || !len || *len < sizeof(int)) { fail(c, G_EINVAL); return; }
    HLen hlen = sizeof val;
    int found = 0;
    if (is_so_error(level, opt)) {
        int he = 0;
        getsockopt(f.s, SOL_SOCKET, SO_ERROR, (char *)&he, &hlen);
        val = he ? game_errno(he) : 0;
        found = 1;
    } else if (is_so_type(level, opt)) {
        val = f.type;
        found = 1;
    }
    for (int i = 0; i < OPT_SLOTS && !found; i++) {
        if (f.opts[i].used && f.opts[i].level == level && f.opts[i].opt == opt) {
            val = f.opts[i].val;
            found = 1;
        }
    }
    if (!found && f.kind == K_SOCK && opt_host(level, opt, f.type == 1, &hl, &ho))
        getsockopt(f.s, hl, ho, (char *)&val, &hlen);
    mtfmp_mem_thaw(arg_x(c, 3), sizeof val);
    mtfmp_mem_thaw(arg_x(c, 4), sizeof *len);
    memcpy(v, &val, sizeof val);
    *len = sizeof val;
    ret_x(c, 0);
}

// ---- Name resolution (NPLN redirected to chosen lobby, vendor domains refused)
#ifdef MTFMP_TESTING
char netsock_test_node[256];
char netsock_test_service[32];
int netsock_test_no_dns = 1;
#endif

static int literal_only(void) {
#ifdef MTFMP_TESTING
    return netsock_test_no_dns;
#else
    return 0;
#endif
}

static int eai_game(int e) {
    switch (e) {
    case EAI_AGAIN:    return G_EAI_AGAIN;
    case EAI_FAIL:     return G_EAI_FAIL;
    case EAI_MEMORY:   return G_EAI_MEMORY;
    case EAI_SERVICE:  return G_EAI_SERVICE;
    case EAI_SOCKTYPE: return G_EAI_SOCKTYPE;
    default:           return G_EAI_NONAME;
    }
}

static int is_default_lobby_service(const char *s) {
    return !s || !*s || !strcmp(s, "443") || !strcmp(s, "https");
}

static int route_name(const char *label, const char *node, const char **out_node, const char **out_service,
                      char *host, size_t hcap, char *port, size_t pcap) {
    if (!node) return 0;
    HostKind kind = hostmap_classify(node);
    if (kind == HOST_NPLN && g_cfg.mode == MTFMP_ONLINE && online_lobby(host, hcap, port, pcap)) {
        *out_node = host;
        if (out_service && is_default_lobby_service(*out_service)) *out_service = port;
        mod_trace("net: %s \"%.100s\" -> lobby %s:%s", label, node, host,
                  (out_service && *out_service) ? *out_service : port);
        return 0;
    }
    if (kind == HOST_NPLN || kind == HOST_VENDOR) {
        mod_log("net: %s \"%.100s\" refused (%s)", label, node, hostmap_kind_name(kind));
        return G_EAI_NONAME;
    }
    return 0;
}

static int resolve_host(const char *node, const char *service, int flags, int socktype, int protocol,
                        struct addrinfo **res) {
    struct addrinfo hints;
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_INET;
    hints.ai_socktype = socktype == 1 ? SOCK_STREAM : socktype == 2 ? SOCK_DGRAM : 0;
    hints.ai_protocol = protocol == 6 ? IPPROTO_TCP : protocol == 17 ? IPPROTO_UDP : 0;
    hints.ai_flags = (flags & 1 ? AI_PASSIVE : 0) | (flags & 2 ? AI_CANONNAME : 0) | (flags & 4 ? AI_NUMERICHOST : 0);
#ifdef MTFMP_TESTING
    snprintf(netsock_test_node, sizeof netsock_test_node, "%s", node ? node : "(null)");
    snprintf(netsock_test_service, sizeof netsock_test_service, "%s", service ? service : "(null)");
#endif
    if (literal_only()) hints.ai_flags |= AI_NUMERICHOST;
    int away = mtfmp_core_away();
    int r = getaddrinfo(node, service, &hints, res);
    mtfmp_core_back(&away);
    return r;
}

enum { GAI_SIZE = 0x30, GAI_MAX = 16 };
static const char kGaiMagic[8] = "MTFMPai";

static void getaddrinfo_common(MtfCpu *c, const char *label, int cpp_layout) {
    const char *node = arg_p(c, 0), *service = arg_p(c, 1);
    const uint8_t *gh = arg_p(c, 2);
    uint64_t *res_out = arg_p(c, 3);
    char host[256], port[16];
    int32_t flags = 0, family = 0, socktype = 0, protocol = 0;
    if (gh) {
        memcpy(&flags, gh, 4);
        memcpy(&family, gh + 4, 4);
        memcpy(&socktype, gh + 8, 4);
        memcpy(&protocol, gh + 12, 4);
    }
    int e = route_name(label, node, &node, &service, host, sizeof host, port, sizeof port);
    if (e || family == G_AF_INET6) {
        ret_x(c, (uint64_t)(e ? e : G_EAI_NONAME));
        return;
    }
    struct addrinfo *list = NULL;
    e = resolve_host(node, service, flags, socktype, protocol, &list);
    if (e || !list) {
        mod_trace("net: %s \"%.100s\" failed (%d)", label, node ? node : "(null)", e);
        ret_x(c, (uint64_t)eai_game(e));
        return;
    }
    int n = 0;
    size_t canon = list->ai_canonname ? strlen(list->ai_canonname) + 1 : 0;
    for (struct addrinfo *a = list; a && n < GAI_MAX; a = a->ai_next)
        n += (a->ai_family == AF_INET && a->ai_addr);
    if (!n || !res_out) {
        freeaddrinfo(list);
        ret_x(c, (uint64_t)G_EAI_NONAME);
        return;
    }
    size_t size = 16 + (size_t)n * (GAI_SIZE + 16) + canon;
    resolve_crt();
    uint64_t kind = 3;
    uint64_t block = (MTF_PLUGIN_HAS(g_api, guest_alloc) && g_api->guest_alloc) ? g_api->guest_alloc(size) : 0;
    if (!block && g_malloc_fn && g_free_fn) {
        block = g_api->call(c, g_malloc_fn, 1, (uint64_t)size);
        kind = 1;
    }
    if (!block) {
        block = (uint64_t)(uintptr_t)malloc(size);
        kind = 2;
    }
    if (!block) {
        freeaddrinfo(list);
        ret_x(c, (uint64_t)G_EAI_MEMORY);
        return;
    }
    mtfmp_mem_thaw(block, size);
    uint8_t *b = mtf_guest_ptr(block);
    uint8_t *nodes = b + 16;
    uint8_t *addrs = nodes + (size_t)n * GAI_SIZE;
    uint8_t *name = addrs + (size_t)n * 16;
    memset(b, 0, size);
    memcpy(b, kGaiMagic, 8);
    memcpy(b + 8, &kind, 8);
    if (canon) memcpy(name, list->ai_canonname, canon);
    int i = 0;
    for (struct addrinfo *a = list; a && i < n; a = a->ai_next) {
        if (a->ai_family != AF_INET || !a->ai_addr) continue;
        uint8_t *g = nodes + (size_t)i * GAI_SIZE, *sa = addrs + (size_t)i * 16;
        int32_t v[4] = {flags, G_AF_INET, a->ai_socktype == SOCK_DGRAM ? 2 : 1,
                        a->ai_protocol == IPPROTO_UDP ? 17 : 6};
        uint32_t alen = 16;
        uint64_t p;
        if (!a->ai_socktype) v[2] = socktype;
        if (!a->ai_protocol) v[3] = protocol;
        memcpy(g, v, 16);
        memcpy(g + 0x10, &alen, 4);
        uint64_t p_canon = (canon && !i) ? (uint64_t)(uintptr_t)name : 0;
        uint64_t p_addr = (uint64_t)(uintptr_t)sa;
        if (cpp_layout) {
            memcpy(g + 0x18, &p_addr, 8);
            memcpy(g + 0x20, &p_canon, 8);
        } else {
            memcpy(g + 0x18, &p_canon, 8);
            memcpy(g + 0x20, &p_addr, 8);
        }
        p = (i + 1 < n) ? (uint64_t)(uintptr_t)(g + GAI_SIZE) : 0;
        memcpy(g + 0x28, &p, 8);
        alen = 16;
        sa_game((const struct sockaddr_in *)(const void *)a->ai_addr, 0, sa, &alen);
        i++;
    }
    freeaddrinfo(list);
    mtfmp_mem_thaw(arg_x(c, 3), sizeof *res_out);
    *res_out = (uint64_t)(uintptr_t)nodes;
    ret_x(c, 0);
}

static void ov_getaddrinfo(MtfCpu *c) { getaddrinfo_common(c, "getaddrinfo", 0); }
static void ov_getaddrinfo_cpp(MtfCpu *c) { getaddrinfo_common(c, "getaddrinfo(cpp)", 1); }

static void ov_freeaddrinfo(MtfCpu *c) {
    uint8_t *nodes = arg_p(c, 0);
    if (!nodes) return;
    uint8_t *b = nodes - 16;
    uint64_t kind = 0;
    if (memcmp(b, kGaiMagic, 8) != 0) return;
    memcpy(&kind, b + 8, 8);
    memset(b, 0, 8);
    if (kind == 1 && g_free_fn) g_api->call(c, g_free_fn, 1, (uint64_t)(uintptr_t)b);
    else if (kind == 2) free(b);
    else if (kind == 3 && MTF_PLUGIN_HAS(g_api, guest_free) && g_api->guest_free)
        g_api->guest_free((uint64_t)(uintptr_t)b);
}

static void ov_gethostbyname(MtfCpu *c) {
    static _Thread_local struct {
        uint64_t name, aliases;
        int32_t type, length;
        uint64_t list, no_alias, addrs[5];
        uint8_t ip[4][4];
        char text[256];
    } h;
    const char *node = arg_p(c, 0);
    char host[256], port[16];
    struct addrinfo *list = NULL;
    if (!node || route_name("gethostbyname", node, &node, NULL, host, sizeof host, port, sizeof port) ||
        resolve_host(node, NULL, 0, 0, 0, &list) || !list) {
        ret_x(c, 0);
        return;
    }
    memset(&h, 0, sizeof h);
    snprintf(h.text, sizeof h.text, "%s", node);
    h.name = (uint64_t)(uintptr_t)h.text;
    h.aliases = (uint64_t)(uintptr_t)&h.no_alias;
    h.type = G_AF_INET;
    h.length = 4;
    h.list = (uint64_t)(uintptr_t)h.addrs;
    int n = 0;
    for (struct addrinfo *a = list; a && n < 4; a = a->ai_next) {
        if (a->ai_family != AF_INET || !a->ai_addr) continue;
        memcpy(h.ip[n], &((const struct sockaddr_in *)(const void *)a->ai_addr)->sin_addr, 4);
        h.addrs[n] = (uint64_t)(uintptr_t)h.ip[n];
        n++;
    }
    freeaddrinfo(list);
    ret_x(c, n ? (uint64_t)(uintptr_t)&h : 0);
}

static void ov_getnameinfo(MtfCpu *c) {
    struct sockaddr_in a;
    char *host = arg_p(c, 2), *serv = arg_p(c, 4);
    if (!sa_host(arg_p(c, 0), arg_x(c, 1), &a)) { ret_x(c, (uint64_t)G_EAI_FAMILY); return; }
    const uint8_t *ip = (const uint8_t *)&a.sin_addr;
    if (host && arg_x(c, 3)) {
        mtfmp_mem_thaw(arg_x(c, 2), (size_t)arg_x(c, 3));
        snprintf(host, (size_t)arg_x(c, 3), "%u.%u.%u.%u", ip[0], ip[1], ip[2], ip[3]);
    }
    if (serv && arg_x(c, 5)) {
        mtfmp_mem_thaw(arg_x(c, 4), (size_t)arg_x(c, 5));
        snprintf(serv, (size_t)arg_x(c, 5), "%u", (unsigned)ntohs(a.sin_port));
    }
    ret_x(c, 0);
}

static void ov_last_error(MtfCpu *c) {
    resolve_crt();
    uint64_t loc = g_errno_loc_fn ? g_api->call(c, g_errno_loc_fn, 0) : 0;
    ret_x(c, (uint64_t)(uint32_t)(loc ? *(int *)mtf_guest_ptr(loc) : t_errno));
}

// ---- sysctl getifaddrs for ICE/WebRTC interface discovery
enum { IFL_SIZE = 56 + 80 };
static uint32_t host_ipv4(void);

static size_t iflist(uint8_t *b) {
    uint32_t ip = host_ipv4();
    uint32_t mask = ip == htonl(0x7f000001) ? htonl(0xff000000) : htonl(0xffffff00);
    uint32_t brd = ip | ~mask;
    const uint16_t flags = 0x8843;
    const uint8_t data[8] = {6, 0, 6, 14, 2, 0, 0, 8};
    static const char name[] = "wl0";
    memset(b, 0, IFL_SIZE);
    uint8_t *m = b;
    m[0] = 56; m[2] = 5; m[3] = 0x0e; m[4] = 0x10;
    memcpy(m + 8, &flags, 2);
    m[12] = 1; m[16] = 32; m[18] = 24;
    memcpy(m + 24, data, 8);
    m[32] = 24; m[33] = 18; m[34] = 1; m[36] = 6; m[37] = sizeof name - 1; m[38] = 6;
    memcpy(m + 40, name, sizeof name - 1);
    m[40 + sizeof name - 1] = 2;
    memcpy(m + 40 + sizeof name + 1, &ip, 4);
    m += 56;
    m[0] = 80; m[2] = 5; m[3] = 0x0c; m[4] = 0xa4;
    memcpy(m + 8, &flags, 2);
    m[12] = 1; m[16] = 32; m[18] = 24;
    memcpy(m + 24, data, 8);
    const uint32_t three[3] = {mask, ip, brd};
    for (int i = 0; i < 3; i++) {
        uint8_t *sa = m + 32 + 16 * i;
        sa[0] = 16;
        sa[1] = G_AF_INET;
        memcpy(sa + 4, &three[i], 4);
    }
    return IFL_SIZE;
}

static void ov_sysctl(MtfCpu *c) {
    const int32_t *mib = arg_p(c, 0);
    uint64_t n = arg_x(c, 1), *oldlen = arg_p(c, 3);
    uint8_t *old = arg_p(c, 2);
    int32_t m[6] = {0};
    if (mib) memcpy(m, mib, (n > 6 ? 6 : (size_t)n) * sizeof m[0]);
    if (n != 6 || m[0] != 4 || m[1] != 17 || m[4] != 5 || (m[3] && m[3] != G_AF_INET) || !oldlen) {
        fail(c, G_EOPNOTSUPP);
        return;
    }
    uint8_t list[IFL_SIZE];
    size_t size = iflist(list);
    mtfmp_mem_thaw(arg_x(c, 3), sizeof *oldlen);
    if (old && *oldlen < size) {
        fail(c, G_ENOMEM);
        return;
    }
    if (old) {
        mtfmp_mem_thaw(arg_x(c, 2), size);
        memcpy(old, list, size);
    }
    *oldlen = size;
    ret_x(c, 0);
}

static void ov_libc_read(MtfCpu *c) {
    if (fd_mine((int)arg_x(c, 0))) ov_read(c);
    else ret_x(c, g_api->call_original(c));
}
static void ov_libc_write(MtfCpu *c) {
    if (fd_mine((int)arg_x(c, 0))) ov_write(c);
    else ret_x(c, g_api->call_original(c));
}
static void ov_libc_fcntl(MtfCpu *c) {
    if (fd_mine((int)arg_x(c, 0))) ov_fcntl(c);
    else ret_x(c, g_api->call_original(c));
}
static void ov_translate_fd(MtfCpu *c) {
    if (!fd_mine((int)arg_x(c, 0))) ret_x(c, g_api->call_original(c));
}

// ---- nn::nifm (dormant until online engaged or configured, otherwise delegates to stock/LDN)
static uint32_t host_ipv4(void) {
    static atomic_uint cached;
    uint32_t ip = atomic_load(&cached);
    if (ip) return ip;
    ip = htonl(0x7f000001);
    HSock s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s != H_NONE) {
        struct sockaddr_in a;
        HLen alen = sizeof a;
        memset(&a, 0, sizeof a);
        a.sin_family = AF_INET;
        a.sin_port = htons(53);
        a.sin_addr.s_addr = htonl(0x08080808);
        if (connect(s, (const struct sockaddr *)&a, sizeof a) == 0 &&
            getsockname(s, (struct sockaddr *)&a, &alen) == 0 && a.sin_addr.s_addr) {
            ip = a.sin_addr.s_addr;
        }
        h_close(s);
    }
    atomic_store(&cached, ip);
    return ip;
}

static int nifm_online_active(void) {
    if (g_cfg.mode != MTFMP_ONLINE) return g_cfg.mode == MTFMP_TRACE && g_cfg.net;
    return online_engaged() || g_cfg.server_set || g_cfg.ticket[0] ||
           seat_status(NULL, 0, NULL, 0, NULL, 0) != SEAT_NONE;
}

static void ov_nifm_avail(MtfCpu *c) {
    if (nifm_online_active()) {
        ret_x(c, 1);
        return;
    }
    if (delegate_stock(c, "_ZN2nn4nifm18IsNetworkAvailableEv")) return;
    ret_x(c, 0);
}

static void ov_nifm_on_hold(MtfCpu *c) {
    if (nifm_online_active()) {
        ret_x(c, 0);
        return;
    }
    if (delegate_stock(c, "_ZN2nn4nifm22IsNetworkRequestOnHoldEv")) return;
    ret_x(c, 0);
}

static void ov_nifm_submit(MtfCpu *c) {
    if (nifm_online_active()) {
        ret_x(c, 0);
        return;
    }
    if (delegate_stock(c, "_ZN2nn4nifm20SubmitNetworkRequestEv")) return;
    ret_x(c, 0);
}

static void ov_nifm_submit_wait(MtfCpu *c) {
    (void)c;
    ret_x(c, 0);
}

static void ov_nifm_cancel(MtfCpu *c) {
    if (nifm_online_active()) {
        ret_x(c, 0);
        return;
    }
    if (delegate_stock(c, "_ZN2nn4nifm20CancelNetworkRequestEv")) return;
    ret_x(c, 0);
}

static void ov_nifm_handle_err(MtfCpu *c) { ret_x(c, 0); }

static void ov_nifm_ip(MtfCpu *c) {
    if (!nifm_online_active() &&
        delegate_stock(c, "_ZN2nn4nifm26GetCurrentPrimaryIpAddressEPNS_6socket6InAddrE"))
        return;
    uint32_t ip = host_ipv4();
    if (arg_x(c, 0)) {
        mtfmp_mem_thaw(arg_x(c, 0), 4);
        memcpy(arg_p(c, 0), &ip, 4);
    }
    ret_x(c, 0);
}

static void ov_nifm_ipconfig(MtfCpu *c) {
    if (!nifm_online_active() &&
        delegate_stock(c, "_ZN2nn4nifm22GetCurrentIpConfigInfoEPNS_6socket6InAddrES3_S3_S3_S3_"))
        return;
    uint32_t ip = host_ipv4();
    uint32_t mask = htonl(0xffffff00);
    uint32_t gw = (ip & mask) | htonl(1);
    uint32_t none = 0;
    const uint32_t *vals[5] = {&ip, &mask, &gw, &gw, &none};
    for (int i = 0; i < 5; i++) {
        if (arg_x(c, i)) {
            mtfmp_mem_thaw(arg_x(c, i), 4);
            memcpy(arg_p(c, i), vals[i], 4);
        }
    }
    ret_x(c, 0);
}

// ---- Registration table
#define S "_ZN2nn6socket"
static const struct {
    const char *name;
    MtfGuestFn fn;
} kNet[] = {
    {"socket", ov_socket}, {"nnsocketSocket", ov_socket}, {S "6SocketEiii", ov_socket},
    {S "6SocketENS0_6FamilyENS0_4TypeENS0_8ProtocolE", ov_socket},
    {S "12SocketExemptEiii", ov_socket}, {S "12SocketExemptENS0_6FamilyENS0_4TypeENS0_8ProtocolE", ov_socket},
    {"close", ov_libc_close}, {"nnsocketClose", ov_close}, {S "5CloseEi", ov_nn_close},
    {"bind", ov_bind}, {"nnsocketBind", ov_bind}, {S "4BindEiPK8sockaddrj", ov_bind}, {S "4BindEiPKNS0_8SockAddrEj", ov_bind},
    {"connect", ov_connect}, {"nnsocketConnect", ov_connect}, {S "7ConnectEiPK8sockaddrj", ov_connect},
    {S "7ConnectEiPKNS0_8SockAddrEj", ov_connect},
    {"listen", ov_listen}, {"nnsocketListen", ov_listen}, {S "6ListenEii", ov_listen},
    {"accept", ov_accept}, {"nnsocketAccept", ov_accept}, {S "6AcceptEiP8sockaddrPj", ov_accept},
    {S "6AcceptEiPNS0_8SockAddrEPj", ov_accept},
    {"getsockname", ov_getsockname}, {"nnsocketGetSockName", ov_getsockname},
    {S "11GetSockNameEiP8sockaddrPj", ov_getsockname}, {S "11GetSockNameEiPNS0_8SockAddrEPj", ov_getsockname},
    {"getpeername", ov_getpeername}, {"nnsocketGetPeerName", ov_getpeername},
    {S "11GetPeerNameEiP8sockaddrPj", ov_getpeername}, {S "11GetPeerNameEiPNS0_8SockAddrEPj", ov_getpeername},
    {"shutdown", ov_shutdown}, {"nnsocketShutdown", ov_shutdown},
    {S "8ShutdownEii", ov_shutdown}, {S "8ShutdownEiNS0_14ShutdownMethodE", ov_shutdown},
    {"recv", ov_recv}, {"nnsocketRecv", ov_recv}, {S "4RecvEiPvmi", ov_recv}, {S "4RecvEiPvmNS0_7MsgFlagE", ov_recv},
    {"send", ov_send}, {"nnsocketSend", ov_send}, {S "4SendEiPKvmi", ov_send}, {S "4SendEiPKvmNS0_7MsgFlagE", ov_send},
    {"recvfrom", ov_recvfrom}, {"nnsocketRecvFrom", ov_recvfrom},
    {S "8RecvFromEiPvmiP8sockaddrPj", ov_recvfrom}, {S "8RecvFromEiPvmNS0_7MsgFlagEPNS0_8SockAddrEPj", ov_recvfrom},
    {"sendto", ov_sendto}, {"nnsocketSendTo", ov_sendto},
    {S "6SendToEiPKvmiPK8sockaddrj", ov_sendto}, {S "6SendToEiPKvmNS0_7MsgFlagEPKNS0_8SockAddrEj", ov_sendto},
    {"sendmsg", ov_sendmsg}, {"nnsocketSendMsg", ov_sendmsg},
    {S "7SendMsgEiPK6msghdri", ov_sendmsg}, {S "7SendMsgEiPKNS0_6MsgHdrENS0_7MsgFlagE", ov_sendmsg},
    {"recvmsg", ov_recvmsg}, {"nnsocketRecvMsg", ov_recvmsg},
    {S "7RecvMsgEiP6msghdri", ov_recvmsg}, {S "7RecvMsgEiPNS0_6MsgHdrENS0_7MsgFlagE", ov_recvmsg},
    {"read", ov_libc_read}, {"nnsocketRead", ov_read}, {S "4ReadEiPvm", ov_read},
    {"write", ov_libc_write}, {"nnsocketWrite", ov_write}, {S "5WriteEiPKvm", ov_write},
    {"poll", ov_poll}, {"nnsocketPoll", ov_poll},
    {S "4PollEP6pollfdmi", ov_poll}, {S "4PollEPNS0_6PollFdEmi", ov_poll},
    {"select", ov_select}, {"nnsocketSelect", ov_select},
    {S "6SelectEiP6fd_setS2_S2_P7timeval", ov_select}, {S "6SelectEiPNS0_5FdSetES2_S2_PNS0_7TimeValE", ov_select},
    {"fcntl", ov_libc_fcntl}, {"nnsocketFcntl", ov_fcntl},
    {S "5FcntlEiiz", ov_fcntl}, {S "5FcntlEiNS0_12FcntlCommandEz", ov_fcntl},
    {"setsockopt", ov_setsockopt}, {"nnsocketSetSockOpt", ov_setsockopt},
    {S "10SetSockOptEiiiPKvj", ov_setsockopt}, {S "10SetSockOptEiNS0_5LevelENS0_6OptionEPKvj", ov_setsockopt},
    {"getsockopt", ov_getsockopt}, {"nnsocketGetSockOpt", ov_getsockopt},
    {S "10GetSockOptEiiiPvPj", ov_getsockopt}, {S "10GetSockOptEiNS0_5LevelENS0_6OptionEPvPj", ov_getsockopt},
    {"getaddrinfo", ov_getaddrinfo}, {"nnsocketGetAddrInfo", ov_getaddrinfo},
    {S "11GetAddrInfoEPKcS2_PK8addrinfoPPS3_", ov_getaddrinfo}, {S "11GetAddrInfoEPKcS2_PKNS0_8AddrInfoEPPS3_", ov_getaddrinfo_cpp},
    {"freeaddrinfo", ov_freeaddrinfo}, {"nnsocketFreeAddrInfo", ov_freeaddrinfo},
    {S "12FreeAddrInfoEP8addrinfo", ov_freeaddrinfo}, {S "12FreeAddrInfoEPNS0_8AddrInfoE", ov_freeaddrinfo},
    {"gethostbyname", ov_gethostbyname}, {"nnsocketGetHostByName", ov_gethostbyname},
    {S "13GetHostByNameEPKc", ov_gethostbyname}, {S "16GetHostEntByNameEPKc", ov_gethostbyname},
    {"getnameinfo", ov_getnameinfo}, {"nnsocketGetNameInfo", ov_getnameinfo},
    {S "11GetNameInfoEPK8sockaddrjPcjS4_ji", ov_getnameinfo}, {S "11GetNameInfoEPKNS0_8SockAddrEjPcmS4_mNS0_12NameInfoFlagE", ov_getnameinfo},
    {"nnsocketEventFd", ov_eventfd}, {S "7EventFdEmNS0_12EventFdFlagsE", ov_eventfd},
    {"nnsocketEventFdRead", ov_eventfd_read}, {S "11EventFdReadEiPm", ov_eventfd_read},
    {"nnsocketEventFdWrite", ov_eventfd_write}, {S "12EventFdWriteEim", ov_eventfd_write},
    {"nnsocketGetLastErrno", ov_last_error}, {S "12GetLastErrnoEv", ov_last_error}, {S "12GetLastErrorEv", ov_last_error},
    {"nnsocketSysctl", ov_sysctl}, {S "6SysctlEPimPvPmS2_m", ov_sysctl},
    {"_nnmusl_socket_TranslateNnmuslFileDescriptorOrPassThrough", ov_translate_fd},
    // nn::nifm (matching mtf-recompiled/runtime/ov_net.c)
    {"_ZN2nn4nifm18IsNetworkAvailableEv", ov_nifm_avail},
    {"_ZN2nn4nifm22IsNetworkRequestOnHoldEv", ov_nifm_on_hold},
    {"_ZN2nn4nifm24IsNetworkRequestOnHoldEv", ov_nifm_on_hold},
    {"_ZN2nn4nifm20SubmitNetworkRequestEv", ov_nifm_submit},
    {"_ZN2nn4nifm27SubmitNetworkRequestAndWaitEv", ov_nifm_submit_wait},
    {"_ZN2nn4nifm20CancelNetworkRequestEv", ov_nifm_cancel},
    {"_ZN2nn4nifm31HandleNetworkRequestErrorResultEv", ov_nifm_handle_err},
    {"_ZN2nn4nifm26GetCurrentPrimaryIpAddressEPNS_6socket6InAddrE", ov_nifm_ip},
    {"_ZN2nn4nifm26GetCurrentPrimaryIpAddressEP7in_addr", ov_nifm_ip},
    {"_ZN2nn4nifm22GetCurrentIpConfigInfoEPNS_6socket6InAddrES3_S3_S3_S3_", ov_nifm_ipconfig},
    {"_ZN2nn4nifm22GetCurrentIpConfigInfoEP7in_addrS2_S2_S2_S2_", ov_nifm_ipconfig},
};
#undef S
enum { N_NET = (int)(sizeof kNet / sizeof kNet[0]) };

static int g_installed;

int netsock_claims(const char *name) {
    if (!g_installed || !name) return 0;
    for (int i = 0; i < N_NET; i++) {
        if (!strcmp(kNet[i].name, name)) return 1;
    }
    return 0;
}

int netsock_install(void) {
#ifdef _WIN32
    WSADATA d;
    if (WSAStartup(MAKEWORD(2, 2), &d) != 0) {
        mod_log("net: WSAStartup failed");
        return -1;
    }
#endif
    lock();
    for (int i = 0; i < FD_SLOTS; i++) {
        if (g_fds[i].kind != K_FREE) h_close(g_fds[i].s);
        g_fds[i].kind = K_FREE;
    }
    unlock();
    atomic_store(&g_resolved, 0);
    int n = 0;
    for (int i = 0; i < N_NET; i++) {
        if (g_api->override_symbol(kNet[i].name, kNet[i].fn)) n++;
    }
    g_installed = 1;
    uint32_t ip = host_ipv4();
    const uint8_t *b = (const uint8_t *)&ip;
    mod_log("net: %d/%d socket + nifm overrides registered (host %u.%u.%u.%u)",
            n, N_NET, b[0], b[1], b[2], b[3]);
    return n;
}

#ifdef MTFMP_TESTING
void netsock_test_reset(void) {
    lock();
    for (int i = 0; i < FD_SLOTS; i++) {
        if (g_fds[i].kind != K_FREE) h_close(g_fds[i].s);
        g_fds[i].kind = K_FREE;
    }
    unlock();
    g_installed = 0;
}

MtfGuestFn netsock_test_lookup(const char *sym) {
    for (int i = 0; i < N_NET; i++) {
        if (!strcmp(kNet[i].name, sym)) return kNet[i].fn;
    }
    return NULL;
}
#endif

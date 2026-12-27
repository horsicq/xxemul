/* Copyright (c) 2026 hors<horsicq@gmail.com> */

/* Safe in-emulator loopback network (feature 8).
 *
 * This layer gives a guest a working BSD-style socket API that is confined to
 * 127.0.0.1 inside the SAME guest: a program can create sockets, bind, listen,
 * connect, accept and exchange data with itself. No packet ever leaves the
 * emulator, so running an untrusted sample can never reach the host network --
 * the emulator stays offline by construction, as it always has been.
 *
 * The core is backend-agnostic: it manages abstract socket ids and a per-socket
 * receive FIFO. Each OS backend maps its own descriptor model (Linux/FreeBSD
 * file descriptors, Winsock SOCKET handles, a DOS packet-driver handle) onto a
 * socket id and translates the negative Linux-style errno returned here. */

#include "xxemul_internal.h"
#include <stdlib.h>
#include <string.h>

/* Linux-style errno values the backends translate as needed. */
#define NET_EBADF 9
#define NET_EAGAIN 11
#define NET_EINVAL 22
#define NET_EMFILE 24
#define NET_EPIPE 32
#define NET_EOPNOTSUPP 95
#define NET_EAFNOSUPPORT 97
#define NET_EADDRINUSE 98
#define NET_ECONNRESET 104
#define NET_ENOBUFS 105
#define NET_EISCONN 106
#define NET_ENOTCONN 107
#define NET_ECONNREFUSED 111

#define NET_STATE_FREE 0u
#define NET_STATE_CREATED 1u
#define NET_STATE_BOUND 2u
#define NET_STATE_LISTENING 3u
#define NET_STATE_CONNECTED 4u
#define NET_STATE_CLOSED 5u

xxemul_net *xxemul_net_state(xxemul *emulator)
{
    if (!emulator) return NULL;
    if (!emulator->net) {
        emulator->net = (xxemul_net *)calloc(1u, sizeof(*emulator->net));
        if (emulator->net) emulator->net->next_ephemeral = 49152u; /* IANA ephemeral base */
    }
    return emulator->net;
}

void xxemul_net_destroy(xxemul *emulator)
{
    unsigned i;
    if (!emulator || !emulator->net) return;
    for (i = 0u; i < XXEMUL_NET_SOCKETS; ++i) free(emulator->net->socks[i].rx);
    free(emulator->net);
    emulator->net = NULL;
}

static xxemul_net_socket *net_slot(xxemul *emulator, int sock)
{
    xxemul_net *net = emulator ? emulator->net : NULL;
    if (!net || sock < 0 || (unsigned)sock >= XXEMUL_NET_SOCKETS) return NULL;
    if (!net->socks[sock].used) return NULL;
    return &net->socks[sock];
}

static int net_alloc(xxemul_net *net)
{
    unsigned i;
    for (i = 0u; i < XXEMUL_NET_SOCKETS; ++i) {
        if (!net->socks[i].used) {
            xxemul_net_socket *s = &net->socks[i];
            memset(s, 0, sizeof(*s));
            s->used = 1u;
            s->peer = -1;
            return (int)i;
        }
    }
    return -NET_EMFILE;
}

/* Append bytes to a socket's receive FIFO, growing and compacting as needed. */
static int net_push(xxemul_net_socket *s, const uint8_t *data, size_t len)
{
    if (!len) return 0;
    if (s->rx_head && s->rx_head == s->rx_len) { s->rx_len = 0u; s->rx_head = 0u; }
    if (s->rx_len + len > s->rx_cap) {
        size_t want = s->rx_len - s->rx_head + len;
        /* Compact consumed prefix first. */
        if (s->rx_head) {
            memmove(s->rx, s->rx + s->rx_head, s->rx_len - s->rx_head);
            s->rx_len -= s->rx_head;
            s->rx_head = 0u;
        }
        if (s->rx_len + len > s->rx_cap) {
            size_t cap = s->rx_cap ? s->rx_cap : 256u;
            uint8_t *grown;
            while (cap < s->rx_len + len) {
                if (cap > (size_t)1 << 28) return -NET_ENOBUFS; /* 256 MiB ceiling */
                cap *= 2u;
            }
            grown = (uint8_t *)realloc(s->rx, cap);
            if (!grown) return -NET_ENOBUFS;
            s->rx = grown;
            s->rx_cap = cap;
        }
        (void)want;
    }
    memcpy(s->rx + s->rx_len, data, len);
    s->rx_len += len;
    return 0;
}

static size_t net_available(const xxemul_net_socket *s) { return s->rx_len - s->rx_head; }

int xxemul_net_open(xxemul *emulator, int domain, int type)
{
    xxemul_net *net = xxemul_net_state(emulator);
    int idx;
    if (!net) return -NET_ENOBUFS;
    if (domain != 1 && domain != 2) return -NET_EAFNOSUPPORT; /* AF_UNIX / AF_INET only */
    if (type != 1 && type != 2) return -NET_EOPNOTSUPP;       /* STREAM / DGRAM only */
    idx = net_alloc(net);
    if (idx < 0) return idx;
    net->socks[idx].domain = (uint8_t)domain;
    net->socks[idx].type = (uint8_t)type;
    net->socks[idx].state = NET_STATE_CREATED;
    net->socks[idx].local_ip = XXEMUL_NET_LOOPBACK;
    return idx;
}

/* Is any live socket already bound to (port) for this type? */
static xxemul_net_socket *net_find_bound(xxemul_net *net, uint8_t type, uint16_t port, int skip)
{
    unsigned i;
    for (i = 0u; i < XXEMUL_NET_SOCKETS; ++i) {
        xxemul_net_socket *s = &net->socks[i];
        if ((int)i == skip || !s->used || s->type != type) continue;
        if (s->local_port == port &&
            (s->state == NET_STATE_BOUND || s->state == NET_STATE_LISTENING || s->state == NET_STATE_CONNECTED))
            return s;
    }
    return NULL;
}

int xxemul_net_bind(xxemul *emulator, int sock, uint32_t ip, uint16_t port)
{
    xxemul_net_socket *s = net_slot(emulator, sock);
    if (!s) return -NET_EBADF;
    if (s->state != NET_STATE_CREATED) return -NET_EINVAL;
    (void)ip; /* loopback only; the bind address is not otherwise honored */
    if (port && net_find_bound(emulator->net, s->type, port, sock)) return -NET_EADDRINUSE;
    if (!port) { /* auto-assign an ephemeral port */
        xxemul_net *net = emulator->net;
        do { if (++net->next_ephemeral == 0u) net->next_ephemeral = 49152u; }
        while (net_find_bound(net, s->type, net->next_ephemeral, sock));
        port = net->next_ephemeral;
    }
    s->local_ip = XXEMUL_NET_LOOPBACK;
    s->local_port = port;
    s->state = NET_STATE_BOUND;
    return 0;
}

int xxemul_net_listen(xxemul *emulator, int sock, int backlog)
{
    xxemul_net_socket *s = net_slot(emulator, sock);
    (void)backlog;
    if (!s) return -NET_EBADF;
    if (s->type != 1u) return -NET_EOPNOTSUPP;
    if (s->state != NET_STATE_BOUND && s->state != NET_STATE_LISTENING) return -NET_EINVAL;
    s->state = NET_STATE_LISTENING;
    return 0;
}

int xxemul_net_connect(xxemul *emulator, int sock, uint32_t ip, uint16_t port)
{
    xxemul_net *net = emulator ? emulator->net : NULL;
    xxemul_net_socket *s = net_slot(emulator, sock);
    if (!s || !net) return -NET_EBADF;
    /* Loopback only: any non-loopback destination is refused, never routed out. */
    if (ip != XXEMUL_NET_LOOPBACK && ip != 0u) return -NET_ECONNREFUSED;

    if (s->type == 2u) { /* datagram: connect just records the default peer */
        if (s->state == NET_STATE_CREATED) {
            int b = xxemul_net_bind(emulator, sock, XXEMUL_NET_LOOPBACK, 0u);
            if (b < 0) return b;
        }
        s->peer_ip = XXEMUL_NET_LOOPBACK;
        s->peer_port = port;
        s->state = NET_STATE_CONNECTED;
        return 0;
    }

    if (s->state == NET_STATE_CONNECTED) return -NET_EISCONN;
    if (s->state == NET_STATE_CREATED) {
        int b = xxemul_net_bind(emulator, sock, XXEMUL_NET_LOOPBACK, 0u);
        if (b < 0) return b;
        s = net_slot(emulator, sock);
    }
    {
        xxemul_net_socket *listener = NULL;
        unsigned i;
        int server;
        for (i = 0u; i < XXEMUL_NET_SOCKETS; ++i) {
            xxemul_net_socket *c = &net->socks[i];
            if (c->used && c->type == 1u && c->state == NET_STATE_LISTENING && c->local_port == port) { listener = c; break; }
        }
        if (!listener) return -NET_ECONNREFUSED;
        if (listener->backlog_count >= XXEMUL_NET_BACKLOG) return -NET_ECONNREFUSED;
        /* Manufacture the server-side peer socket. */
        server = net_alloc(net);
        if (server < 0) return server;
        s = net_slot(emulator, sock); /* net_alloc may not move, but re-fetch for safety */
        listener = net_find_bound(net, 1u, port, -1);
        if (!listener) { net->socks[server].used = 0u; return -NET_ECONNREFUSED; }
        net->socks[server].domain = s->domain;
        net->socks[server].type = 1u;
        net->socks[server].state = NET_STATE_CONNECTED;
        net->socks[server].local_ip = XXEMUL_NET_LOOPBACK;
        net->socks[server].local_port = port;
        net->socks[server].peer_ip = XXEMUL_NET_LOOPBACK;
        net->socks[server].peer_port = s->local_port;
        net->socks[server].peer = sock;
        s->peer = server;
        s->peer_ip = XXEMUL_NET_LOOPBACK;
        s->peer_port = port;
        s->state = NET_STATE_CONNECTED;
        listener->backlog[listener->backlog_count++] = server;
    }
    return 0;
}

int xxemul_net_accept(xxemul *emulator, int sock, uint32_t *peer_ip, uint16_t *peer_port)
{
    xxemul_net_socket *s = net_slot(emulator, sock);
    int server;
    unsigned k;
    if (!s) return -NET_EBADF;
    if (s->state != NET_STATE_LISTENING) return -NET_EINVAL;
    if (!s->backlog_count) return -NET_EAGAIN; /* no pending connection; caller retries */
    server = s->backlog[0];
    for (k = 1u; k < s->backlog_count; ++k) s->backlog[k - 1u] = s->backlog[k];
    --s->backlog_count;
    {
        xxemul_net_socket *ss = net_slot(emulator, server);
        if (peer_ip) *peer_ip = ss ? ss->peer_ip : XXEMUL_NET_LOOPBACK;
        if (peer_port) *peer_port = ss ? ss->peer_port : 0u;
    }
    return server;
}

long xxemul_net_send(xxemul *emulator, int sock, const uint8_t *data, size_t len)
{
    xxemul_net_socket *s = net_slot(emulator, sock);
    xxemul_net_socket *peer;
    if (!s) return -NET_EBADF;
    if (s->type != 1u) return -NET_EOPNOTSUPP;
    if (s->state != NET_STATE_CONNECTED) return -NET_ENOTCONN;
    peer = net_slot(emulator, s->peer);
    if (!peer || peer->state == NET_STATE_CLOSED) return -NET_EPIPE;
    if (net_push(peer, data, len) < 0) return -NET_ENOBUFS;
    return (long)len;
}

long xxemul_net_sendto(xxemul *emulator, int sock, const uint8_t *data, size_t len, uint32_t ip, uint16_t port)
{
    xxemul_net_socket *s = net_slot(emulator, sock);
    xxemul_net_socket *dst;
    uint8_t header[8];
    if (!s) return -NET_EBADF;
    if (s->type == 1u) return xxemul_net_send(emulator, sock, data, len);
    if (ip != XXEMUL_NET_LOOPBACK && ip != 0u) {
        if (s->state == NET_STATE_CONNECTED) { ip = s->peer_ip; port = s->peer_port; }
        else return -NET_ECONNREFUSED;
    }
    if (!port && s->state == NET_STATE_CONNECTED) port = s->peer_port;
    if (s->state == NET_STATE_CREATED) {
        int b = xxemul_net_bind(emulator, sock, XXEMUL_NET_LOOPBACK, 0u);
        if (b < 0) return b;
        s = net_slot(emulator, sock);
    }
    dst = net_find_bound(emulator->net, 2u, port, -1);
    if (!dst) return (long)len; /* datagram dropped: no listener, but send "succeeds" */
    /* Frame: src ip(4, big-endian) | src port(2, big-endian) | length(2, big-endian). */
    header[0] = (uint8_t)(s->local_ip >> 24); header[1] = (uint8_t)(s->local_ip >> 16);
    header[2] = (uint8_t)(s->local_ip >> 8);  header[3] = (uint8_t)s->local_ip;
    header[4] = (uint8_t)(s->local_port >> 8); header[5] = (uint8_t)s->local_port;
    header[6] = (uint8_t)(len >> 8); header[7] = (uint8_t)len;
    if (net_push(dst, header, 8u) < 0) return -NET_ENOBUFS;
    if (len && net_push(dst, data, len) < 0) return -NET_ENOBUFS;
    return (long)len;
}

int xxemul_net_ready(xxemul *emulator, int sock, int write, uint64_t *data)
{
    xxemul_net_socket *s = net_slot(emulator, sock), *peer;
    *data = 0;
    if (!s) return 1; /* an error is reported at once */
    if (s->state == NET_STATE_LISTENING) return !write && (*data = s->backlog_count) != 0u;
    if (write) return s->type != 1u || s->state == NET_STATE_CONNECTED || s->state == NET_STATE_CLOSED;
    if ((*data = net_available(s)) != 0u) return 1;
    if (s->type != 1u || (s->state != NET_STATE_CONNECTED && s->state != NET_STATE_CLOSED)) return 0;
    peer = net_slot(emulator, s->peer);
    return !peer || peer->state == NET_STATE_CLOSED;
}

long xxemul_net_recv(xxemul *emulator, int sock, uint8_t *data, size_t len)
{
    xxemul_net_socket *s = net_slot(emulator, sock);
    size_t avail, take;
    if (!s) return -NET_EBADF;
    if (s->type != 1u) return xxemul_net_recvfrom(emulator, sock, data, len, NULL, NULL);
    if (s->state != NET_STATE_CONNECTED && s->state != NET_STATE_CLOSED) return -NET_ENOTCONN;
    avail = net_available(s);
    if (!avail) {
        xxemul_net_socket *peer = net_slot(emulator, s->peer);
        if (!peer || peer->state == NET_STATE_CLOSED) return 0; /* orderly EOF */
        return -NET_EAGAIN; /* single-threaded core cannot block; caller retries */
    }
    take = avail < len ? avail : len;
    if (take && data) memcpy(data, s->rx + s->rx_head, take);
    s->rx_head += take;
    return (long)take;
}

long xxemul_net_recvfrom(xxemul *emulator, int sock, uint8_t *data, size_t len, uint32_t *ip, uint16_t *port)
{
    xxemul_net_socket *s = net_slot(emulator, sock);
    uint8_t header[8];
    uint32_t src_ip; uint16_t src_port; size_t dlen, take;
    if (!s) return -NET_EBADF;
    if (s->type == 1u) {
        long r = xxemul_net_recv(emulator, sock, data, len);
        if (r >= 0) { if (ip) *ip = s->peer_ip; if (port) *port = s->peer_port; }
        return r;
    }
    if (net_available(s) < 8u) return -NET_EAGAIN; /* no datagram queued */
    memcpy(header, s->rx + s->rx_head, 8u);
    s->rx_head += 8u;
    src_ip = ((uint32_t)header[0] << 24) | ((uint32_t)header[1] << 16) | ((uint32_t)header[2] << 8) | header[3];
    src_port = (uint16_t)(((uint16_t)header[4] << 8) | header[5]);
    dlen = (size_t)(((size_t)header[6] << 8) | header[7]);
    take = dlen < len ? dlen : len;
    if (take && data) memcpy(data, s->rx + s->rx_head, take);
    s->rx_head += dlen; /* datagram boundary: discard any untaken remainder */
    if (ip) *ip = src_ip;
    if (port) *port = src_port;
    return (long)take;
}

int xxemul_net_close(xxemul *emulator, int sock)
{
    xxemul_net_socket *s = net_slot(emulator, sock);
    xxemul_net_socket *peer;
    if (!s) return -NET_EBADF;
    peer = net_slot(emulator, s->peer);
    if (peer && peer->peer == sock) { peer->peer = -1; } /* leave peer's buffered data readable */
    free(s->rx);
    memset(s, 0, sizeof(*s));
    s->peer = -1;
    s->state = NET_STATE_FREE;
    return 0;
}

int xxemul_net_shutdown(xxemul *emulator, int sock, int how)
{
    xxemul_net_socket *s = net_slot(emulator, sock);
    (void)how;
    if (!s) return -NET_EBADF;
    s->state = NET_STATE_CLOSED;
    return 0;
}

int xxemul_net_set_nonblock(xxemul *emulator, int sock, int on)
{
    xxemul_net_socket *s = net_slot(emulator, sock);
    if (!s) return -NET_EBADF;
    s->nonblock = on ? 1u : 0u;
    return 0;
}

int xxemul_net_getsockname(xxemul *emulator, int sock, uint32_t *ip, uint16_t *port)
{
    xxemul_net_socket *s = net_slot(emulator, sock);
    if (!s) return -NET_EBADF;
    if (ip) *ip = s->local_ip;
    if (port) *port = s->local_port;
    return 0;
}

int xxemul_net_getpeername(xxemul *emulator, int sock, uint32_t *ip, uint16_t *port)
{
    xxemul_net_socket *s = net_slot(emulator, sock);
    if (!s) return -NET_EBADF;
    if (s->state != NET_STATE_CONNECTED) return -NET_ENOTCONN;
    if (ip) *ip = s->peer_ip;
    if (port) *port = s->peer_port;
    return 0;
}

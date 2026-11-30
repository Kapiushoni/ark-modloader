// udptun: runs inside the Android device that hosts the game (ARK listen server on UDP 7777).
// Accepts TCP connections on 127.0.0.1:<tcp_port> (reached from the PC through `adb forward`)
// and relays length-prefixed datagrams ([u16 big-endian length][data]) between each connection
// and its own UDP socket talking to 127.0.0.1:<udp_port>, so the server sees one client per
// connection. The PC side is tools/netplay/netplay_relay.py.
//
//   udptun [tcp_port=7778] [udp_port=7777]
#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#define MAXC 64

struct Conn {
    int tcp, udp;
    uint8_t buf[2 + 65535];
    size_t have;
};

static struct Conn conns[MAXC];
static int nconns;

static void Drop(int i) {
    fprintf(stderr, "udptun: client %d closed\n", conns[i].tcp);
    close(conns[i].tcp);
    close(conns[i].udp);
    conns[i] = conns[--nconns];
}

static int SendAll(int fd, const uint8_t* p, size_t n) {
    while (n) {
        ssize_t w = send(fd, p, n, MSG_NOSIGNAL);
        if (w < 0) { if (errno == EINTR) continue; return -1; }
        p += w; n -= (size_t)w;
    }
    return 0;
}

int main(int argc, char** argv) {
    int tcpPort = argc > 1 ? atoi(argv[1]) : 7778, udpPort = argc > 2 ? atoi(argv[2]) : 7777;
    signal(SIGPIPE, SIG_IGN);
    int ls = socket(AF_INET, SOCK_STREAM, 0), one = 1;
    setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    struct sockaddr_in a = {0};
    a.sin_family = AF_INET;
    a.sin_port = htons(tcpPort);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(ls, (struct sockaddr*)&a, sizeof a) || listen(ls, 16)) { perror("udptun: listen"); return 1; }
    fprintf(stderr, "udptun: tcp 127.0.0.1:%d <-> udp 127.0.0.1:%d\n", tcpPort, udpPort);

    struct sockaddr_in game = {0};
    game.sin_family = AF_INET;
    game.sin_port = htons(udpPort);
    game.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

    for (;;) {
        struct pollfd p[1 + 2 * MAXC];
        p[0].fd = ls; p[0].events = POLLIN;
        for (int i = 0; i < nconns; ++i) {
            p[1 + 2 * i] = (struct pollfd){conns[i].tcp, POLLIN, 0};
            p[2 + 2 * i] = (struct pollfd){conns[i].udp, POLLIN, 0};
        }
        int n = nconns;
        if (poll(p, 1 + 2 * n, -1) < 0) { if (errno == EINTR) continue; perror("poll"); return 1; }
        for (int i = n - 1; i >= 0; --i) {
            struct Conn* c = &conns[i];
            if (p[2 + 2 * i].revents & POLLIN) {  // game -> client
                uint8_t d[2 + 65535];
                ssize_t r = recv(c->udp, d + 2, 65535, 0);
                if (r > 0) {
                    d[0] = (uint8_t)(r >> 8); d[1] = (uint8_t)r;
                    if (SendAll(c->tcp, d, (size_t)r + 2)) { Drop(i); continue; }
                }
            }
            if (p[1 + 2 * i].revents & (POLLIN | POLLHUP | POLLERR)) {  // client -> game
                ssize_t r = recv(c->tcp, c->buf + c->have, sizeof c->buf - c->have, 0);
                if (r <= 0) { Drop(i); continue; }
                c->have += (size_t)r;
                size_t off = 0;
                while (c->have - off >= 2) {
                    size_t len = ((size_t)c->buf[off] << 8) | c->buf[off + 1];
                    if (c->have - off < 2 + len) break;
                    send(c->udp, c->buf + off + 2, len, 0);
                    off += 2 + len;
                }
                memmove(c->buf, c->buf + off, c->have - off);
                c->have -= off;
            }
        }
        if (p[0].revents & POLLIN) {
            int t = accept(ls, NULL, NULL);
            if (t < 0) continue;
            if (nconns == MAXC) { close(t); continue; }
            setsockopt(t, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
            int u = socket(AF_INET, SOCK_DGRAM, 0);
            connect(u, (struct sockaddr*)&game, sizeof game);
            conns[nconns].tcp = t;
            conns[nconns].udp = u;
            conns[nconns].have = 0;
            ++nconns;
            fprintf(stderr, "udptun: client %d connected\n", t);
        }
    }
}

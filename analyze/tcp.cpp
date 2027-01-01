/*
 * Sends the records to the server on the PC: see tcp.h.
 */
#include <sys/types.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <errno.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "record.h"
#include "tcp.h"

#define CONNECT_MS      3000        // Longest time to connect
#define RETRY_MS        1000        // Between the attempts with ANALYZE_SERVER
#define LOST_MS         10000       // The connection is lost if the server does not answer
#define SEND_BUFFER     0x400000

enum tcp_state
{
    TCP_OFF,
    TCP_SEARCH,
    TCP_CONNECTING,
    TCP_ON
};

static enum tcp_state state = TCP_OFF;
static int sock = -1;               // UDP in TCP_SEARCH, otherwise TCP
static struct sockaddr_in server;
static int64_t start_time;
static size_t start_sent;           // Bytes of struct stream_start

static int64_t get_ms(void)
{
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

void tcp_close(void)
{
    if (state == TCP_ON)
        fprintf(stderr, "Disconnected from the server\n");
    if (sock >= 0)
        close(sock);
    sock = -1;
    state = TCP_OFF;
}

static void start_search(void)
{
    struct sockaddr_in addr;
    int on = 1;

    start_time = get_ms();
    state = TCP_SEARCH;

    if (getenv("ANALYZE_SERVER"))
        return;

    sock = socket(AF_INET, SOCK_DGRAM | SOCK_NONBLOCK, 0);
    if (sock < 0)
        return;

    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(RECORD_PORT);
    addr.sin_addr.s_addr = htonl(INADDR_ANY);

    setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
    if (bind(sock, (struct sockaddr *)&addr, sizeof(addr)))
    {
        perror("UDP port");
        close(sock);
        sock = -1;
    }
}

/* True if the address of the server is known */
static bool find_server(void)
{
    const char *name = getenv("ANALYZE_SERVER");
    struct announce msg;
    struct sockaddr_in from;
    socklen_t len = sizeof(from);

    if (name)
    {
        if (get_ms() - start_time < RETRY_MS)
            return false;

        start_time = get_ms();
        memset(&server, 0, sizeof(server));
        server.sin_family = AF_INET;
        server.sin_port = htons(RECORD_PORT);
        return inet_pton(AF_INET, name, &server.sin_addr) == 1;
    }

    if (sock < 0)
    {
        if (get_ms() - start_time >= RETRY_MS)
            start_search();
        return false;
    }

    while (recvfrom(sock, &msg, sizeof(msg), 0, (struct sockaddr *)&from, &len) == (ssize_t)sizeof(msg))
    {
        if (msg.magic == ANNOUNCE_MAGIC && msg.version == STREAM_VERSION && msg.port > 0 && msg.port < 0x10000)
        {
            server = from;
            server.sin_port = htons((uint16_t)msg.port);
            return true;
        }
        len = sizeof(from);
    }
    return false;
}

static void start_connect(void)
{
    int size = SEND_BUFFER;
    int on = 1;
    int idle = 5;
    int interval = 2;
    int count = 3;
    unsigned int timeout = LOST_MS;

    if (sock >= 0)
        close(sock);

    sock = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK, 0);
    if (sock < 0)
    {
        state = TCP_OFF;
        return;
    }

    setsockopt(sock, SOL_SOCKET, SO_SNDBUF, &size, sizeof(size));
    setsockopt(sock, IPPROTO_TCP, TCP_NODELAY, &on, sizeof(on));

    // See that the PC is gone, also without data to send
    setsockopt(sock, SOL_SOCKET, SO_KEEPALIVE, &on, sizeof(on));
    setsockopt(sock, IPPROTO_TCP, TCP_KEEPIDLE, &idle, sizeof(idle));
    setsockopt(sock, IPPROTO_TCP, TCP_KEEPINTVL, &interval, sizeof(interval));
    setsockopt(sock, IPPROTO_TCP, TCP_KEEPCNT, &count, sizeof(count));
    setsockopt(sock, IPPROTO_TCP, TCP_USER_TIMEOUT, &timeout, sizeof(timeout));

    start_time = get_ms();
    start_sent = 0;
    state = TCP_CONNECTING;

    if (connect(sock, (struct sockaddr *)&server, sizeof(server)) && errno != EINPROGRESS)
        tcp_close();
}

static void check_connect(void)
{
    struct pollfd fds;
    char name[INET_ADDRSTRLEN];
    int error = 0;
    socklen_t len = sizeof(error);

    fds.fd = sock;
    fds.events = POLLOUT;
    fds.revents = 0;

    if (poll(&fds, 1, 0) > 0)
    {
        if (getsockopt(sock, SOL_SOCKET, SO_ERROR, &error, &len) || error)
            tcp_close();
        else
        {
            state = TCP_ON;
            fprintf(stderr, "Connected to the server %s\n",
                    inet_ntop(AF_INET, &server.sin_addr, name, sizeof(name)));
        }
    }
    else if (get_ms() - start_time >= CONNECT_MS)
        tcp_close();
}

/* The server sends nothing, so this only sees if it has closed the connection */
static void check_connection(void)
{
    char data[64];
    ssize_t count = recv(sock, data, sizeof(data), 0);

    if (count == 0 || (count < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR))
        tcp_close();
}

void tcp_update(void)
{
    switch (state)
    {
        case TCP_OFF:
            start_search();
            break;

        case TCP_SEARCH:
            if (find_server())
                start_connect();
            break;

        case TCP_CONNECTING:
            check_connect();
            break;

        case TCP_ON:
            check_connection();
            break;
    }
}

bool tcp_connected(void)
{
    return state == TCP_ON;
}

int tcp_fd(short *events)
{
    *events = state == TCP_CONNECTING ? POLLOUT : POLLIN;
    return sock;
}

static size_t send_some(const void *data, size_t size)
{
    ssize_t count = send(sock, data, size, MSG_NOSIGNAL);

    if (count >= 0)
        return (size_t)count;

    if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)
        tcp_close();
    return 0;
}

size_t tcp_send(const void *data, size_t size)
{
    struct stream_start start = { STREAM_MAGIC, STREAM_VERSION };

    if (state != TCP_ON)
        return 0;

    if (start_sent < sizeof(start))
    {
        start_sent += send_some((const char *)&start + start_sent, sizeof(start) - start_sent);
        if (start_sent < sizeof(start))
            return 0;
    }
    return send_some(data, size);
}

void tcp_wait_send(int ms)
{
    struct pollfd fds;

    fds.fd = sock;
    fds.events = POLLOUT;
    fds.revents = 0;
    poll(&fds, 1, ms);
}

#ifndef TCP_H
#define TCP_H

#include <stddef.h>

/*
 * Sends the records to the server on the PC, see record.h. Nothing here waits, except
 * tcp_wait_send.
 *
 * The server is found with its announcements on the local network. If it is on another
 * network, its IP address can be given in the environment variable ANALYZE_SERVER.
 */

/* Finds the server, connects, and sees if the connection is lost. Call it often. */
void tcp_update(void);

void tcp_close(void);

bool tcp_connected(void);

/* The socket to wait for, and what for (poll), or -1 */
int tcp_fd(short *events);

/* Sends as much as possible. Returns the number of bytes, 0 if the server is behind or the
   connection was lost. */
size_t tcp_send(const void *data, size_t size);

/* Waits until more can be sent */
void tcp_wait_send(int ms);

#endif

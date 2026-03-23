/*
 * Message Passing IPC Demo - Unix Domain Socket Client
 *
 * Connects to the Unix socket server and receives messages.
 * Demonstrates the receiving side of message passing.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>

#define SOCKET_PATH "/tmp/ipc_demo.sock"
#define BUF_SIZE 256

int main(void) {
    printf("=== Unix Domain Socket Client ===\n\n");

    /* 1. Create socket */
    int sock_fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (sock_fd == -1) {
        perror("socket failed");
        return 1;
    }

    /* 2. Connect to server */
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    strncpy(addr.sun_path, SOCKET_PATH, sizeof(addr.sun_path) - 1);

    printf("[Client PID %d] Connecting to %s...\n", getpid(), SOCKET_PATH);

    if (connect(sock_fd, (struct sockaddr *)&addr, sizeof(addr)) == -1) {
        perror("connect failed (is server running?)");
        return 1;
    }
    printf("[Client] Connected!\n\n");

    /* 3. Receive messages */
    struct timespec start, end;
    clock_gettime(CLOCK_MONOTONIC, &start);

    char buf[BUF_SIZE];
    int count = 0;
    ssize_t bytes;

    while ((bytes = recv(sock_fd, buf, sizeof(buf) - 1, 0)) > 0) {
        buf[bytes] = '\0';

        /* recv() is a system call:
         *   1. If no data, kernel puts us to sleep (blocking)
         *   2. When data arrives, kernel wakes us up
         *   3. Kernel copies from socket buffer to our buffer
         *   4. Return to userspace
         *
         * Note: we receive serialized JSON — no struct layout issues!
         * Endianness, padding, alignment don't matter.
         */
        printf("[Client] recv: %s\n", buf);
        count++;
    }

    clock_gettime(CLOCK_MONOTONIC, &end);
    double elapsed = (end.tv_sec - start.tv_sec) +
                     (end.tv_nsec - start.tv_nsec) / 1e9;

    printf("\n[Client] Received %d messages in %.4f seconds\n", count, elapsed);
    printf("[Client] Data path: server send() → kernel copy → kernel buffer → kernel copy → our recv()\n");
    printf("[Client] Serialized format (JSON) avoided all struct layout/endianness issues.\n");

    /* Send ACK */
    send(sock_fd, "ACK", 4, 0);

    close(sock_fd);
    return 0;
}

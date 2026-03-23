/*
 * Message Passing IPC Demo - Unix Domain Socket Server
 *
 * Demonstrates: Full-duplex, connection-oriented IPC on the same host.
 * Like TCP but bypasses the network stack — stays local.
 *
 * Key concepts shown:
 *   - Unix domain sockets use the filesystem namespace
 *   - Full-duplex: both sides can send and receive
 *   - Kernel still copies data (two copies per message)
 *   - Blocking recv() — kernel puts process to sleep until data arrives
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <errno.h>

#define SOCKET_PATH "/tmp/ipc_demo.sock"
#define NUM_MESSAGES 10
#define BUF_SIZE 256

int main(void) {
    printf("=== Unix Domain Socket Server ===\n\n");
    printf("Unix sockets: like TCP but local-only. No network stack overhead.\n");
    printf("Full-duplex, message boundaries preserved with SOCK_DGRAM.\n\n");

    /* Remove stale socket file */
    unlink(SOCKET_PATH);

    /* 1. Create socket */
    int server_fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (server_fd == -1) {
        perror("socket failed");
        return 1;
    }

    /* 2. Bind to filesystem path */
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    strncpy(addr.sun_path, SOCKET_PATH, sizeof(addr.sun_path) - 1);

    if (bind(server_fd, (struct sockaddr *)&addr, sizeof(addr)) == -1) {
        perror("bind failed");
        return 1;
    }

    /* 3. Listen */
    if (listen(server_fd, 1) == -1) {
        perror("listen failed");
        return 1;
    }

    printf("[Server PID %d] Listening on %s\n", getpid(), SOCKET_PATH);
    printf("[Server] Waiting for client connection...\n\n");

    /* 4. Accept connection */
    int client_fd = accept(server_fd, NULL, NULL);
    if (client_fd == -1) {
        perror("accept failed");
        return 1;
    }
    printf("[Server] Client connected!\n\n");

    /* 5. Send messages */
    struct timespec start, end;
    clock_gettime(CLOCK_MONOTONIC, &start);

    for (int i = 0; i < NUM_MESSAGES; i++) {
        char msg[BUF_SIZE];
        /* Using text format — serialization makes layout mismatches irrelevant */
        snprintf(msg, sizeof(msg),
                 "{\"seq\":%d,\"type\":%d,\"value\":%.4f,\"text\":\"Unix socket msg #%d\"}",
                 i + 1, i % 3, (i + 1) * 1.61803, i + 1);

        /* send() is a system call:
         *   1. User → kernel context switch
         *   2. Kernel copies data from our buffer to socket buffer
         *   3. Return to userspace
         */
        ssize_t sent = send(client_fd, msg, strlen(msg) + 1, 0);
        if (sent == -1) {
            perror("send failed");
            break;
        }

        printf("[Server] sent: %s\n", msg);
        usleep(100000);
    }

    clock_gettime(CLOCK_MONOTONIC, &end);
    double elapsed = (end.tv_sec - start.tv_sec) +
                     (end.tv_nsec - start.tv_nsec) / 1e9;

    printf("\n[Server] Sent %d messages in %.4f seconds\n", NUM_MESSAGES, elapsed);

    /* Wait for client ACK */
    char ack[16];
    recv(client_fd, ack, sizeof(ack), 0);
    printf("[Server] Received ACK from client. Shutting down.\n");

    close(client_fd);
    close(server_fd);
    unlink(SOCKET_PATH);

    return 0;
}

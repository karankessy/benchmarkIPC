/*
 * Message Passing IPC Demo - TCP Socket Server
 *
 * Demonstrates: Same API as Unix sockets, but works ACROSS hosts.
 * This is the mechanism that makes distributed systems possible.
 *
 * Key concepts shown:
 *   - TCP sockets use IP addresses, not filesystem paths
 *   - Same send/recv API as Unix sockets
 *   - Can work across machines (the boundary shared memory can't cross)
 *   - Extra overhead: TCP/IP stack processing on top of kernel copies
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <time.h>

#define PORT 9876
#define NUM_MESSAGES 10
#define BUF_SIZE 256

int main(void) {
    printf("=== TCP Socket Server ===\n\n");
    printf("TCP sockets: same API as Unix sockets, but works across hosts.\n");
    printf("Added overhead: TCP/IP stack (checksums, sequencing, etc.)\n\n");

    /* 1. Create TCP socket */
    int server_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (server_fd == -1) {
        perror("socket failed");
        return 1;
    }

    /* Allow port reuse */
    int opt = 1;
    setsockopt(server_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    /* 2. Bind to address */
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK); /* 127.0.0.1 */
    addr.sin_port = htons(PORT);

    if (bind(server_fd, (struct sockaddr *)&addr, sizeof(addr)) == -1) {
        perror("bind failed");
        return 1;
    }

    if (listen(server_fd, 1) == -1) {
        perror("listen failed");
        return 1;
    }

    printf("[TCP Server PID %d] Listening on 127.0.0.1:%d\n", getpid(), PORT);
    printf("[TCP Server] Could listen on 0.0.0.0 to accept connections from OTHER machines.\n");
    printf("[TCP Server] That's the key difference from shared memory — this crosses host boundaries.\n\n");

    /* 3. Accept */
    int client_fd = accept(server_fd, NULL, NULL);
    if (client_fd == -1) {
        perror("accept failed");
        return 1;
    }
    printf("[TCP Server] Client connected!\n\n");

    /* 4. Send messages */
    struct timespec start, end;
    clock_gettime(CLOCK_MONOTONIC, &start);

    for (int i = 0; i < NUM_MESSAGES; i++) {
        char msg[BUF_SIZE];
        snprintf(msg, sizeof(msg),
                 "{\"seq\":%d,\"type\":%d,\"value\":%.4f,\"text\":\"TCP msg #%d\",\"host\":\"%s\"}",
                 i + 1, i % 3, (i + 1) * 2.23607, i + 1, "127.0.0.1");

        /*
         * send() path for TCP:
         *   1. User → kernel context switch
         *   2. Copy data to kernel socket buffer
         *   3. TCP stack: add sequence numbers, checksums
         *   4. IP stack: add routing headers
         *   5. For localhost: loopback shortcut (no actual NIC)
         *   6. Receiver's kernel: TCP reassembly, checksum verify
         *   7. Copy to receiver's buffer on recv()
         *
         * More overhead than Unix sockets, but can cross machine boundaries.
         */
        send(client_fd, msg, strlen(msg) + 1, 0);

        printf("[TCP Server] sent: %s\n", msg);
        usleep(100000);
    }

    clock_gettime(CLOCK_MONOTONIC, &end);
    double elapsed = (end.tv_sec - start.tv_sec) +
                     (end.tv_nsec - start.tv_nsec) / 1e9;

    printf("\n[TCP Server] Sent %d messages in %.4f seconds\n", NUM_MESSAGES, elapsed);

    char ack[16];
    recv(client_fd, ack, sizeof(ack), 0);
    printf("[TCP Server] Received ACK. Shutting down.\n");

    close(client_fd);
    close(server_fd);
    return 0;
}

/*
 * Message Passing IPC Demo - TCP Socket Client
 *
 * Connects to TCP server. Same code would work if the server
 * was on a completely different machine — just change the IP address.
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
#define BUF_SIZE 256

int main(void) {
    printf("=== TCP Socket Client ===\n\n");

    /* 1. Create socket */
    int sock_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (sock_fd == -1) {
        perror("socket failed");
        return 1;
    }

    /* 2. Connect */
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(PORT);
    inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);

    printf("[TCP Client PID %d] Connecting to 127.0.0.1:%d...\n", getpid(), PORT);

    if (connect(sock_fd, (struct sockaddr *)&addr, sizeof(addr)) == -1) {
        perror("connect failed (is server running?)");
        return 1;
    }
    printf("[TCP Client] Connected!\n");
    printf("[TCP Client] Note: changing the IP would connect to a remote host.\n");
    printf("[TCP Client] Shared memory can NEVER do this.\n\n");

    /* 3. Receive */
    struct timespec start, end;
    clock_gettime(CLOCK_MONOTONIC, &start);

    char buf[BUF_SIZE];
    int count = 0;
    ssize_t bytes;

    while ((bytes = recv(sock_fd, buf, sizeof(buf) - 1, 0)) > 0) {
        buf[bytes] = '\0';
        printf("[TCP Client] recv: %s\n", buf);
        count++;
    }

    clock_gettime(CLOCK_MONOTONIC, &end);
    double elapsed = (end.tv_sec - start.tv_sec) +
                     (end.tv_nsec - start.tv_nsec) / 1e9;

    printf("\n[TCP Client] Received %d messages in %.4f seconds\n", count, elapsed);
    printf("[TCP Client] Data path: send() → kernel → TCP/IP stack → loopback → TCP/IP → kernel → recv()\n");

    send(sock_fd, "ACK", 4, 0);
    close(sock_fd);
    return 0;
}

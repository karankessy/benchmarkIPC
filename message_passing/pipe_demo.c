/*
 * Message Passing IPC Demo - Pipes
 *
 * Demonstrates: Unidirectional byte stream between parent and child.
 * The kernel copies data from writer's address space to reader's.
 *
 * Key concepts shown:
 *   - pipe() creates a unidirectional channel
 *   - Every write/read is a system call through the kernel
 *   - Kernel handles synchronization (read blocks until data available)
 *   - Data is copied: writer buffer → kernel buffer → reader buffer
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/wait.h>
#include <time.h>

#define NUM_MESSAGES 10

struct Message {
    int    sequence;
    int    type;
    double value;
    char   text[64];
};

int main(void) {
    int pipefd[2]; /* pipefd[0] = read end, pipefd[1] = write end */

    printf("=== Pipe IPC Demo ===\n\n");
    printf("Pipes are UNIDIRECTIONAL: one end writes, the other reads.\n");
    printf("Every write() and read() is a system call — the kernel copies data.\n\n");

    if (pipe(pipefd) == -1) {
        perror("pipe failed");
        return 1;
    }

    pid_t pid = fork();
    if (pid == -1) {
        perror("fork failed");
        return 1;
    }

    if (pid == 0) {
        /* ---- Child process (READER) ---- */
        close(pipefd[1]); /* close write end */

        printf("[Child PID %d] Reading from pipe...\n\n", getpid());

        struct Message msg;
        struct timespec start, end;
        clock_gettime(CLOCK_MONOTONIC, &start);

        int count = 0;
        ssize_t bytes;
        while ((bytes = read(pipefd[0], &msg, sizeof(msg))) > 0) {
            /* Each read() is a system call:
             *   1. Trap into kernel
             *   2. Kernel copies from pipe buffer to our address space
             *   3. Return to userspace
             */
            const char *types[] = { "INFO", "WARNING", "CRITICAL" };
            printf("[Child]  recv seq=%d type=%-8s value=%.4f text=\"%s\"\n",
                   msg.sequence, types[msg.type], msg.value, msg.text);
            count++;
        }

        clock_gettime(CLOCK_MONOTONIC, &end);
        double elapsed = (end.tv_sec - start.tv_sec) +
                         (end.tv_nsec - start.tv_nsec) / 1e9;

        printf("\n[Child]  Received %d messages in %.4f seconds\n", count, elapsed);
        printf("[Child]  Each message required: write() syscall → kernel copy → read() syscall\n");

        close(pipefd[0]);
        exit(0);

    } else {
        /* ---- Parent process (WRITER) ---- */
        close(pipefd[0]); /* close read end */

        printf("[Parent PID %d] Writing to pipe...\n\n", getpid());

        struct timespec start, end;
        clock_gettime(CLOCK_MONOTONIC, &start);

        for (int i = 0; i < NUM_MESSAGES; i++) {
            struct Message msg;
            msg.sequence = i + 1;
            msg.type = i % 3;
            msg.value = (i + 1) * 2.71828;
            snprintf(msg.text, sizeof(msg.text),
                     "Pipe msg #%d from PID %d", i + 1, getpid());

            /* Each write() is a system call:
             *   1. Trap into kernel
             *   2. Kernel copies from our buffer to pipe buffer
             *   3. Return to userspace
             */
            write(pipefd[1], &msg, sizeof(msg));

            printf("[Parent] sent seq=%d type=%d value=%.4f\n",
                   msg.sequence, msg.type, msg.value);

            usleep(100000); /* 100ms for readability */
        }

        clock_gettime(CLOCK_MONOTONIC, &end);
        double elapsed = (end.tv_sec - start.tv_sec) +
                         (end.tv_nsec - start.tv_nsec) / 1e9;

        printf("\n[Parent] Sent %d messages in %.4f seconds\n", NUM_MESSAGES, elapsed);

        close(pipefd[1]); /* closing write end signals EOF to reader */
        wait(NULL);        /* wait for child */
    }

    printf("\n=== Pipe Demo Complete ===\n");
    return 0;
}

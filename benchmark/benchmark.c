/*
 * IPC Benchmark: Shared Memory vs Pipe vs Unix Socket vs TCP
 *
 * Sends N messages of a fixed size using each IPC mechanism
 * and reports throughput and latency. This is the comparison
 * that makes the trade-offs concrete.
 *
 * Expected results:
 *   Shared Memory >> Unix Socket > Pipe > TCP (localhost)
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <netinet/in.h>
#include <semaphore.h>
#include <time.h>
#include <errno.h>

#define NUM_MESSAGES    100000
#define MSG_SIZE        64
#define SHM_NAME        "/ipc_bench_shm"
#define SOCK_PATH       "/tmp/ipc_bench.sock"
#define TCP_PORT        9877

static double time_diff_us(struct timespec *start, struct timespec *end) {
    return ((end->tv_sec - start->tv_sec) * 1e6) +
           ((end->tv_nsec - start->tv_nsec) / 1e3);
}

/* ============================================================
 * Benchmark 1: Shared Memory + Spin Lock (no syscalls)
 *
 * Uses atomic flag in shared memory instead of semaphores.
 * Semaphores use syscalls (sem_wait/sem_post), which defeats
 * the whole point of shared memory. A spin lock with atomics
 * keeps everything in userspace.
 * ============================================================ */

struct SpinSlot {
    volatile int ready;         /* 0 = writer can write, 1 = reader can read */
    char _pad1[60];             /* push data to next cache line */
    char data[MSG_SIZE];        /* 64 bytes on its own cache line */
};

static double bench_shared_memory(void) {
    shm_unlink(SHM_NAME);

    int fd = shm_open(SHM_NAME, O_CREAT | O_RDWR, 0600);
    ftruncate(fd, sizeof(struct SpinSlot));
    struct SpinSlot *slot = mmap(NULL, sizeof(struct SpinSlot),
                                  PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    slot->ready = 0;

    pid_t pid = fork();
    if (pid == 0) {
        /* Reader: spin until data is ready, then consume */
        char buf[MSG_SIZE];
        for (int i = 0; i < NUM_MESSAGES; i++) {
            while (__atomic_load_n(&slot->ready, __ATOMIC_ACQUIRE) == 0)
                ; /* spin — no syscall */
            memcpy(buf, (const char *)slot->data, MSG_SIZE);
            __atomic_store_n(&slot->ready, 0, __ATOMIC_RELEASE);
        }
        (void)buf;
        exit(0);
    }

    /* Writer: spin until slot is free, then write */
    char data[MSG_SIZE];
    memset(data, 'A', MSG_SIZE);

    struct timespec start, end;
    clock_gettime(CLOCK_MONOTONIC, &start);

    for (int i = 0; i < NUM_MESSAGES; i++) {
        while (__atomic_load_n(&slot->ready, __ATOMIC_ACQUIRE) != 0)
            ; /* spin — no syscall */
        memcpy(slot->data, data, MSG_SIZE);
        __atomic_store_n(&slot->ready, 1, __ATOMIC_RELEASE);
    }

    wait(NULL);
    clock_gettime(CLOCK_MONOTONIC, &end);

    double elapsed = time_diff_us(&start, &end);

    munmap(slot, sizeof(struct SpinSlot));
    shm_unlink(SHM_NAME);

    return elapsed;
}

/* ============================================================
 * Benchmark 2: Pipe
 * ============================================================ */
static double bench_pipe(void) {
    int pipefd[2];
    pipe(pipefd);

    pid_t pid = fork();
    if (pid == 0) {
        close(pipefd[1]);
        char buf[MSG_SIZE];
        for (int i = 0; i < NUM_MESSAGES; i++) {
            read(pipefd[0], buf, MSG_SIZE);
        }
        close(pipefd[0]);
        exit(0);
    }

    close(pipefd[0]);
    char data[MSG_SIZE];
    memset(data, 'B', MSG_SIZE);

    struct timespec start, end;
    clock_gettime(CLOCK_MONOTONIC, &start);

    for (int i = 0; i < NUM_MESSAGES; i++) {
        write(pipefd[1], data, MSG_SIZE);
    }

    close(pipefd[1]);
    wait(NULL);
    clock_gettime(CLOCK_MONOTONIC, &end);

    return time_diff_us(&start, &end);
}

/* ============================================================
 * Benchmark 3: Unix Domain Socket
 * ============================================================ */
static double bench_unix_socket(void) {
    unlink(SOCK_PATH);

    int sv = socket(AF_UNIX, SOCK_STREAM, 0);
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    strncpy(addr.sun_path, SOCK_PATH, sizeof(addr.sun_path) - 1);
    bind(sv, (struct sockaddr *)&addr, sizeof(addr));
    listen(sv, 1);

    pid_t pid = fork();
    if (pid == 0) {
        int fd = socket(AF_UNIX, SOCK_STREAM, 0);
        connect(fd, (struct sockaddr *)&addr, sizeof(addr));
        char buf[MSG_SIZE];
        for (int i = 0; i < NUM_MESSAGES; i++) {
            recv(fd, buf, MSG_SIZE, MSG_WAITALL);
        }
        close(fd);
        exit(0);
    }

    int client = accept(sv, NULL, NULL);
    char data[MSG_SIZE];
    memset(data, 'C', MSG_SIZE);

    struct timespec start, end;
    clock_gettime(CLOCK_MONOTONIC, &start);

    for (int i = 0; i < NUM_MESSAGES; i++) {
        send(client, data, MSG_SIZE, 0);
    }

    wait(NULL);
    clock_gettime(CLOCK_MONOTONIC, &end);

    close(client);
    close(sv);
    unlink(SOCK_PATH);

    return time_diff_us(&start, &end);
}

/* ============================================================
 * Benchmark 4: TCP Socket (localhost)
 * ============================================================ */
static double bench_tcp(void) {
    int sv = socket(AF_INET, SOCK_STREAM, 0);
    int opt = 1;
    setsockopt(sv, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons(TCP_PORT);
    bind(sv, (struct sockaddr *)&addr, sizeof(addr));
    listen(sv, 1);

    pid_t pid = fork();
    if (pid == 0) {
        int fd = socket(AF_INET, SOCK_STREAM, 0);
        /* Small delay to ensure server is ready */
        usleep(10000);
        connect(fd, (struct sockaddr *)&addr, sizeof(addr));
        char buf[MSG_SIZE];
        for (int i = 0; i < NUM_MESSAGES; i++) {
            recv(fd, buf, MSG_SIZE, MSG_WAITALL);
        }
        close(fd);
        exit(0);
    }

    int client = accept(sv, NULL, NULL);
    char data[MSG_SIZE];
    memset(data, 'D', MSG_SIZE);

    struct timespec start, end;
    clock_gettime(CLOCK_MONOTONIC, &start);

    for (int i = 0; i < NUM_MESSAGES; i++) {
        send(client, data, MSG_SIZE, 0);
    }

    wait(NULL);
    clock_gettime(CLOCK_MONOTONIC, &end);

    close(client);
    close(sv);

    return time_diff_us(&start, &end);
}

/* ============================================================ */

int main(void) {
    printf("╔══════════════════════════════════════════════════════════╗\n");
    printf("║        IPC Benchmark: %d messages × %d bytes        ║\n", NUM_MESSAGES, MSG_SIZE);
    printf("╚══════════════════════════════════════════════════════════╝\n\n");

    printf("Running shared memory benchmark...\n");
    double shm_us = bench_shared_memory();

    printf("Running pipe benchmark...\n");
    double pipe_us = bench_pipe();

    printf("Running Unix socket benchmark...\n");
    double unix_us = bench_unix_socket();

    printf("Running TCP socket benchmark...\n");
    double tcp_us = bench_tcp();

    printf("\n");
    printf("┌──────────────────┬──────────────┬──────────────┬──────────────┐\n");
    printf("│ Mechanism        │ Total (ms)   │ Per-msg (µs) │ Msgs/sec     │\n");
    printf("├──────────────────┼──────────────┼──────────────┼──────────────┤\n");
    printf("│ Shared Memory    │ %10.2f  │ %10.2f  │ %10.0f  │\n",
           shm_us / 1000, shm_us / NUM_MESSAGES, NUM_MESSAGES / (shm_us / 1e6));
    printf("│ Pipe             │ %10.2f  │ %10.2f  │ %10.0f  │\n",
           pipe_us / 1000, pipe_us / NUM_MESSAGES, NUM_MESSAGES / (pipe_us / 1e6));
    printf("│ Unix Socket      │ %10.2f  │ %10.2f  │ %10.0f  │\n",
           unix_us / 1000, unix_us / NUM_MESSAGES, NUM_MESSAGES / (unix_us / 1e6));
    printf("│ TCP (localhost)  │ %10.2f  │ %10.2f  │ %10.0f  │\n",
           tcp_us / 1000, tcp_us / NUM_MESSAGES, NUM_MESSAGES / (tcp_us / 1e6));
    printf("└──────────────────┴──────────────┴──────────────┴──────────────┘\n");

    printf("\n");
    printf("Speed ratios (relative to shared memory):\n");
    printf("  Pipe:        %.1fx slower\n", pipe_us / shm_us);
    printf("  Unix Socket: %.1fx slower\n", unix_us / shm_us);
    printf("  TCP:         %.1fx slower\n", tcp_us / shm_us);

    printf("\nKey takeaway:\n");
    printf("  Shared memory skips the kernel on every message → fastest.\n");
    printf("  Message passing (pipe/socket/TCP) involves kernel copies → slower.\n");
    printf("  But message passing works across hosts. Shared memory never will, its within host communication only, since the same physical memory is shared.\n");

    return 0;
}

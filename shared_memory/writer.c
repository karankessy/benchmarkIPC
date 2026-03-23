/*
 * Shared Memory IPC Demo - Writer Process
 *
 * Demonstrates: Two processes mapping the same physical memory page.
 * The writer creates a shared memory region, writes structured data,
 * and uses POSIX semaphores for synchronization.
 *
 * Key concepts shown:
 *   - shm_open / mmap to create and map shared memory
 *   - Struct layout agreement between processes
 *   - Semaphore-based synchronization (no kernel per-message)
 *   - Cache-line-aware struct padding to avoid false sharing
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <semaphore.h>
#include <time.h>
#include <errno.h>

#define SHM_NAME "/ipc_demo_shm"
#define SEM_WRITER "/ipc_demo_sem_writer"
#define SEM_READER "/ipc_demo_sem_reader"
#define NUM_MESSAGES 10

/*
 * Both writer and reader MUST use the exact same struct definition,
 * compiled with the same compiler and settings. If they disagree on
 * layout (padding, alignment), data will be silently corrupted.
 *
 * We pad to 64 bytes to avoid false sharing on typical cache lines.
 */
struct SharedMessage {
    int      sequence;          /* 4 bytes */
    int      type;              /* 4 bytes */
    double   value;             /* 8 bytes */
    char     text[40];          /* 40 bytes */
    int      done;              /* 4 bytes - signal to stop */
    char     _pad[4];           /* padding to reach 64 bytes (cache line) */
};

/* Shared control block: the message + metadata */
struct SharedRegion {
    struct SharedMessage msg;
};

int main(void) {
    printf("[Writer] Starting shared memory writer...\n");
    printf("[Writer] PID: %d\n\n", getpid());

    /* Unlink any stale shared memory / semaphores from previous runs */
    shm_unlink(SHM_NAME);
    sem_unlink(SEM_WRITER);
    sem_unlink(SEM_READER);

    /* 1. Create shared memory object */
    int shm_fd = shm_open(SHM_NAME, O_CREAT | O_RDWR, 0600);
    if (shm_fd == -1) {
        perror("[Writer] shm_open failed");
        return 1;
    }

    /* 2. Set size */
    if (ftruncate(shm_fd, sizeof(struct SharedRegion)) == -1) {
        perror("[Writer] ftruncate failed");
        return 1;
    }

    /* 3. Map into our virtual address space */
    struct SharedRegion *region = mmap(NULL, sizeof(struct SharedRegion),
                                       PROT_READ | PROT_WRITE,
                                       MAP_SHARED, shm_fd, 0);
    if (region == MAP_FAILED) {
        perror("[Writer] mmap failed");
        return 1;
    }
    close(shm_fd);

    printf("[Writer] Shared memory mapped at virtual address: %p\n", (void *)region);
    printf("[Writer] Struct size: %zu bytes (cache-line aligned)\n\n",
           sizeof(struct SharedMessage));

    /* 4. Create semaphores for synchronization
     *    writer_sem: writer posts when data is ready
     *    reader_sem: reader posts when it has consumed the data
     */
    sem_t *sem_writer = sem_open(SEM_WRITER, O_CREAT, 0600, 0);
    sem_t *sem_reader = sem_open(SEM_READER, O_CREAT, 0600, 1); /* start unlocked for writer */

    if (sem_writer == SEM_FAILED || sem_reader == SEM_FAILED) {
        perror("[Writer] sem_open failed");
        return 1;
    }

    printf("[Writer] Synchronization: using POSIX semaphores\n");
    printf("[Writer] Writing %d messages...\n\n", NUM_MESSAGES);

    /* 5. Write messages */
    struct timespec start, end;
    clock_gettime(CLOCK_MONOTONIC, &start);

    for (int i = 0; i < NUM_MESSAGES; i++) {
        /* Wait for reader to be done with previous message */
        sem_wait(sem_reader);

        /* Write directly to shared memory — no system call, no copy */
        region->msg.sequence = i + 1;
        region->msg.type = (i % 3); /* 0=info, 1=warning, 2=critical */
        region->msg.value = (i + 1) * 3.14159;
        snprintf(region->msg.text, sizeof(region->msg.text),
                 "Message #%d from PID %d", i + 1, getpid());
        region->msg.done = (i == NUM_MESSAGES - 1) ? 1 : 0;

        printf("[Writer] Wrote seq=%d type=%d value=%.4f text=\"%s\"\n",
               region->msg.sequence, region->msg.type,
               region->msg.value, region->msg.text);

        /* Signal reader that data is ready */
        sem_post(sem_writer);

        usleep(100000); /* 100ms delay to make output readable */
    }

    clock_gettime(CLOCK_MONOTONIC, &end);

    double elapsed = (end.tv_sec - start.tv_sec) +
                     (end.tv_nsec - start.tv_nsec) / 1e9;
    printf("\n[Writer] Done. %d messages in %.4f seconds\n", NUM_MESSAGES, elapsed);
    printf("[Writer] Key point: after setup, NO kernel calls were needed per message.\n");
    printf("[Writer] Data went directly from writer's memory to shared physical page.\n");

    /* Cleanup */
    sem_close(sem_writer);
    sem_close(sem_reader);
    munmap(region, sizeof(struct SharedRegion));

    /* Let reader finish before unlinking */
    sleep(2);
    sem_unlink(SEM_WRITER);
    sem_unlink(SEM_READER);
    shm_unlink(SHM_NAME);

    return 0;
}

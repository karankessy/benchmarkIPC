/*
 * Shared Memory IPC Demo - Reader Process
 *
 * Demonstrates: Attaching to existing shared memory created by writer.
 * Both processes see the same physical page at different virtual addresses.
 *
 * Key concepts shown:
 *   - Struct layout MUST match writer exactly (same definition)
 *   - Semaphore wait/post for safe concurrent access
 *   - No kernel involvement per read — just load from mapped memory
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

/*
 * CRITICAL: This struct must be IDENTICAL to the writer's definition.
 * Same types, same order, same padding. If compiled with different
 * flags or a different compiler version that changes alignment,
 * data will be silently wrong.
 */
struct SharedMessage {
    int      sequence;          /* 4 bytes */
    int      type;              /* 4 bytes */
    double   value;             /* 8 bytes */
    char     text[40];          /* 40 bytes */
    int      done;              /* 4 bytes */
    char     _pad[4];           /* padding to 64 bytes */
};

struct SharedRegion {
    struct SharedMessage msg;
};

static const char *type_names[] = { "INFO", "WARNING", "CRITICAL" };

int main(void) {
    printf("[Reader] Starting shared memory reader...\n");
    printf("[Reader] PID: %d\n\n", getpid());

    /* 1. Open existing shared memory (created by writer) */
    int shm_fd = shm_open(SHM_NAME, O_RDWR, 0600);
    if (shm_fd == -1) {
        perror("[Reader] shm_open failed (is writer running?)");
        return 1;
    }

    /* 2. Map into OUR virtual address space
     *    Note: this virtual address will likely differ from writer's.
     *    Same physical page, different virtual addresses.
     */
    struct SharedRegion *region = mmap(NULL, sizeof(struct SharedRegion),
                                       PROT_READ | PROT_WRITE,
                                       MAP_SHARED, shm_fd, 0);
    if (region == MAP_FAILED) {
        perror("[Reader] mmap failed");
        return 1;
    }
    close(shm_fd);

    printf("[Reader] Shared memory mapped at virtual address: %p\n", (void *)region);
    printf("[Reader] (Writer likely has a DIFFERENT virtual address for the SAME physical page)\n\n");

    /* 3. Open semaphores */
    sem_t *sem_writer = sem_open(SEM_WRITER, 0);
    sem_t *sem_reader = sem_open(SEM_READER, 0);

    if (sem_writer == SEM_FAILED || sem_reader == SEM_FAILED) {
        perror("[Reader] sem_open failed");
        return 1;
    }

    printf("[Reader] Waiting for messages...\n\n");

    /* 4. Read messages */
    struct timespec start, end;
    clock_gettime(CLOCK_MONOTONIC, &start);
    int count = 0;

    while (1) {
        /* Wait for writer to post new data */
        sem_wait(sem_writer);

        /* Read directly from shared memory — no system call, no copy */
        printf("[Reader] Read seq=%d type=%s value=%.4f text=\"%s\"\n",
               region->msg.sequence,
               type_names[region->msg.type],
               region->msg.value,
               region->msg.text);
        count++;

        int is_done = region->msg.done;

        /* Signal writer that we've consumed the message */
        sem_post(sem_reader);

        if (is_done) break;
    }

    clock_gettime(CLOCK_MONOTONIC, &end);

    double elapsed = (end.tv_sec - start.tv_sec) +
                     (end.tv_nsec - start.tv_nsec) / 1e9;

    printf("\n[Reader] Done. Received %d messages in %.4f seconds\n", count, elapsed);
    printf("[Reader] No kernel copies happened — data was read straight from shared physical page.\n");

    /* Cleanup */
    sem_close(sem_writer);
    sem_close(sem_reader);
    munmap(region, sizeof(struct SharedRegion));

    return 0;
}

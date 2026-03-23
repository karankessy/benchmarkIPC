# IPC Engineering Documentation

## System Architecture & Design Rationale

This project is a hands-on engineering reference for Inter-Process Communication (IPC) on POSIX systems. It implements four IPC mechanisms in C, benchmarks them head-to-head, and wraps them in a Node.js/Express API server that orchestrates execution, captures output, and exposes live Node.js equivalents.

The system answers one core question: **what is the actual cost of involving the kernel in every message transfer, and when does that cost matter?**

---

## Table of Contents

1. [Architectural Overview](#1-architectural-overview)
2. [Memory Model: The Fundamental Divide](#2-memory-model-the-fundamental-divide)
3. [Shared Memory — Direct Memory Access](#3-shared-memory--direct-memory-access)
4. [Message Passing — Kernel-Mediated Transfer](#4-message-passing--kernel-mediated-transfer)
5. [Benchmark — Quantifying the Trade-Off](#5-benchmark--quantifying-the-trade-off)
6. [Node.js Backend Server](#6-nodejs-backend-server)
7. [Build System](#7-build-system)
8. [Data Flow Diagrams](#8-data-flow-diagrams)
9. [Synchronization Strategy](#9-synchronization-strategy)
10. [Serialization Trade-Offs](#10-serialization-trade-offs)
11. [Pitfalls & Failure Modes](#11-pitfalls--failure-modes)
12. [Design Decisions Log](#12-design-decisions-log)

---

## 1. Architectural Overview

```
ipc/
├── shared_memory/        # Shared memory writer/reader pair (C)
│   ├── writer.c          # Creates shm region, writes structured data
│   ├── reader.c          # Attaches to shm, reads data
│   └── Makefile
├── message_passing/      # Three message passing mechanisms (C)
│   ├── pipe_demo.c       # Fork + pipe: parent writes, child reads
│   ├── unix_socket_server.c  # AF_UNIX SOCK_STREAM server (JSON)
│   ├── unix_socket_client.c  # AF_UNIX client
│   ├── tcp_server.c      # AF_INET TCP server (JSON)
│   ├── tcp_client.c      # AF_INET TCP client
│   └── Makefile
├── benchmark/            # Head-to-head comparison (C)
│   ├── benchmark.c       # 100K msgs × 64 bytes through all 4 mechanisms
│   └── Makefile
├── server/               # Node.js Express API server
│   ├── index.js          # Orchestration layer + live Node IPC demos
│   └── workers/
│       └── pipe_worker.js  # Child process worker for pipe demo
├── Makefile              # Root Makefile: delegates to subdirectories
├── package.json
└── README.md
```

The project has two layers:

- **C layer**: Standalone executables that directly invoke POSIX syscalls. Each demonstrates a single IPC mechanism in isolation, with detailed inline commentary explaining the kernel path each call takes.
- **Node.js layer**: An Express server that compiles and executes the C programs, captures their stdout, and returns structured JSON responses. It also provides pure Node.js implementations of pipe, Unix socket, and TCP IPC for comparison.

---

## 2. Memory Model: The Fundamental Divide

Every process on a POSIX system has a private virtual address space. Process A cannot read or write Process B's memory — the MMU and kernel enforce this. IPC exists because processes need to cooperate despite this isolation.

There are exactly two strategies:

### Strategy 1: Shared Memory
The kernel maps the **same physical page** into both processes' virtual address spaces. After the initial `shm_open` + `mmap` setup, reads and writes go directly to RAM — load and store instructions with no syscall involvement. The processes must synchronize access themselves.

### Strategy 2: Message Passing
The kernel **copies data** between address spaces. One process writes data into a kernel buffer (via `write`, `send`, etc.); the other reads it out. Every message involves at least two context switches and two memory copies. The kernel handles synchronization implicitly (blocking `read`/`recv` sleeps until data is available).

The fundamental trade-off:

| Dimension          | Shared Memory                      | Message Passing                          |
|--------------------|-------------------------------------|------------------------------------------|
| Kernel per message | No (after setup)                   | Yes (every message)                      |
| Copies per message | 0 (writer stores → reader loads)   | 2 (user→kernel→user)                     |
| Context switches   | 0                                  | 2 per message                            |
| Synchronization    | Manual (your problem)              | Implicit (kernel blocks reader)          |
| Cross-host         | Never                              | Yes (TCP sockets)                        |
| Complexity         | High (races, layout, false sharing)| Low-to-moderate                          |

---

## 3. Shared Memory — Direct Memory Access

**Files**: `shared_memory/writer.c`, `shared_memory/reader.c`

### 3.1 Syscall Sequence

```
Writer:                           Reader:
  shm_open(O_CREAT|O_RDWR)         shm_open(O_RDWR)
  ftruncate(sizeof(SharedRegion))
  mmap(MAP_SHARED)                  mmap(MAP_SHARED)
  sem_open(O_CREAT) × 2            sem_open() × 2
  close(shm_fd)                     close(shm_fd)
  ──── setup complete ────          ──── setup complete ────
  sem_wait(sem_reader)              sem_wait(sem_writer)
  memcpy to region->msg             memcpy from region->msg
  sem_post(sem_writer)              sem_post(sem_reader)
  ... repeat ...                    ... until msg.done == 1 ...
```

After `mmap`, the `region` pointer in each process points to the **same physical page** at different virtual addresses. The writer at `0x5000` and the reader at `0x8000` are accessing identical RAM. No syscall occurs when the writer assigns `region->msg.sequence = 5` — that's a CPU store instruction.

### 3.2 Data Structure: Cache-Line-Aware Layout

```c
struct SharedMessage {
    int      sequence;    // 4 bytes
    int      type;        // 4 bytes
    double   value;       // 8 bytes
    char     text[40];    // 40 bytes
    int      done;        // 4 bytes (termination flag)
    char     _pad[4];     // padding → total: 64 bytes
};
```

The struct is padded to exactly **64 bytes** — a typical CPU cache line. This is deliberate: if the struct straddled two cache lines, the CPU would need to fetch both lines on every access. Worse, on multi-core systems, two unrelated variables on the same cache line would cause **false sharing** — cores invalidating each other's caches on every write, destroying performance.

### 3.3 Synchronization: Two-Semaphore Handshake

Two POSIX named semaphores coordinate access:

- `sem_reader` (initial value: 1): Writer waits on this before writing. Value 1 means the slot is free.
- `sem_writer` (initial value: 0): Reader waits on this before reading. Value 1 means data is ready.

The protocol:

```
Writer                           Reader
───────                          ──────
sem_wait(sem_reader)   ←───-┐    
write data to region        │    
sem_post(sem_writer)   ───┐ │    
                          │ │    sem_wait(sem_writer) ←──┐
                          └─┼──→ read data from region   │
                            │    sem_post(sem_reader) ───┘
                            └──→ (writer unblocks)
```

This is a single-slot producer-consumer. Only one message can be in flight at a time. The `done` flag in the struct signals the reader to exit its loop.

### 3.4 Lifecycle & Cleanup

The writer calls `shm_unlink`, `sem_unlink` **at startup** to clear stale artifacts from previous runs. This is important: POSIX shared memory and named semaphores persist beyond process lifetime until explicitly unlinked. The reader's cleanup path calls `sem_close`, `munmap`, and `shm_unlink`.

---

## 4. Message Passing — Kernel-Mediated Transfer

### 4.1 Pipe (`message_passing/pipe_demo.c`)

**What it is**: A unidirectional kernel buffer between a parent and child process.

**Syscall flow**:
```
pipe(pipefd) → fork() → 
  Parent: close(pipefd[0]), write(pipefd[1], &msg, sizeof(msg))
  Child:  close(pipefd[1]), read(pipefd[0], &buf, sizeof(buf))
```

**Kernel path for each message**:
1. `write()` — context switch to kernel, copy `sizeof(Message)` bytes from parent's address space into the pipe's kernel buffer.
2. `read()` — context switch to kernel, copy from pipe's kernel buffer into child's address space.

When the parent closes `pipefd[1]`, `read()` returns 0 (EOF), which the child uses as a termination signal. The pipe only works between processes that share the file descriptor — typically parent/child after `fork()`.

**Data structure**: A `Message` struct with `sequence`, `type`, `value`, `text` — transferred as raw bytes. No serialization needed because both processes are the same binary (same compiler, same struct layout).

### 4.2 Unix Domain Sockets (`unix_socket_server.c` / `unix_socket_client.c`)

**What they are**: Full-duplex sockets that use a filesystem path instead of IP:port. Same-host only, but more capable than pipes (bidirectional, supports unrelated processes).

**Syscall flow**:
```
Server: socket(AF_UNIX, SOCK_STREAM) → bind("/tmp/ipc_demo.sock") 
        → listen() → accept() → send(json_msg) → recv(ack)
Client: socket(AF_UNIX, SOCK_STREAM) → connect("/tmp/ipc_demo.sock") 
        → recv(buf) → send("ACK")
```

**Key design choice**: The data is serialized as **JSON strings**, not raw structs. The server calls `snprintf` to format each message as:
```json
{"seq":1,"type":0,"value":2.2361,"text":"Socket msg #1"}
```

This is a deliberate contrast with shared memory: serialization adds CPU overhead (formatting + parsing), but it decouples the sender and receiver from needing identical struct layouts. If the server is recompiled with a different struct alignment or a new field, the JSON-based client still works.

**Kernel path for `send()`**:
1. User → kernel context switch
2. Copy payload from sender's address space into kernel socket buffer
3. Kernel wakes up receiver if blocked on `recv()`
4. Copy from kernel socket buffer into receiver's address space
5. Kernel → user context switch in receiver

### 4.3 TCP Sockets (`tcp_server.c` / `tcp_client.c`)

**What they are**: Same API as Unix sockets, but routable across hosts.

**Syscall flow**: Identical to Unix sockets except:
- `AF_INET` instead of `AF_UNIX`
- `struct sockaddr_in` with IP + port instead of filesystem path
- Server binds to `INADDR_LOOPBACK` (127.0.0.1), port 9876

**Additional kernel overhead** (compared to Unix sockets):
1. TCP sequence numbering
2. Checksum computation
3. IP routing table lookup
4. Flow control / congestion control state machine
5. On localhost: loopback interface shortcuts the NIC, but TCP stack still processes

The server uses `SO_REUSEADDR` to allow immediate rebinding after the previous instance closes (avoids `EADDRINUSE` during the TCP TIME_WAIT period).

**The boundary**: TCP sockets are the **only** mechanism in this project that can cross host boundaries. Changing `127.0.0.1` to a remote IP makes this distributed IPC. Shared memory can never do this — it requires same physical RAM.

---

## 5. Benchmark — Quantifying the Trade-Off

**File**: `benchmark/benchmark.c`

### 5.1 Methodology

Each mechanism sends **100,000 messages of 64 bytes** between a parent (writer) and child (reader) process. Timing uses `CLOCK_MONOTONIC` with nanosecond precision. The benchmark forks a child for each mechanism, and the parent measures wall time from first write to `wait(NULL)` return.

### 5.2 Critical Design Decision: Spin Lock vs Semaphores

The first version of the benchmark used POSIX semaphores for shared memory synchronization — the same approach as the demo programs. **Shared memory was slower than pipes**. This was counterintuitive until the root cause was identified:

> `sem_wait()` and `sem_post()` are syscalls. They context-switch into the kernel on every invocation. At 100K messages, this adds 200K syscalls — precisely the overhead shared memory is supposed to avoid.

The fix: replace semaphores with an **atomic spin lock** in shared memory:

```c
struct SpinSlot {
    volatile int ready;     // 0 = writer can write, 1 = reader can read
    char _pad1[60];         // push data to next cache line
    char data[MSG_SIZE];    // 64 bytes on its own cache line
};
```

The writer spins:
```c
while (__atomic_load_n(&slot->ready, __ATOMIC_ACQUIRE) != 0) ;  // spin
memcpy(slot->data, data, MSG_SIZE);
__atomic_store_n(&slot->ready, 1, __ATOMIC_RELEASE);
```

The reader spins:
```c
while (__atomic_load_n(&slot->ready, __ATOMIC_ACQUIRE) == 0) ;  // spin
memcpy(buf, slot->data, MSG_SIZE);
__atomic_store_n(&slot->ready, 0, __ATOMIC_RELEASE);
```

**No syscalls anywhere in the hot path**. The spin loop executes entirely in userspace. GCC atomics with `__ATOMIC_ACQUIRE` / `__ATOMIC_RELEASE` memory ordering ensure:
- **Acquire**: All subsequent reads see writes that happened before the corresponding release.
- **Release**: All preceding writes are visible to any thread that performs an acquire load.

This is weaker than `__ATOMIC_SEQ_CST` (sequential consistency) but sufficient for a single-producer/single-consumer slot and significantly cheaper — no full memory barrier.

### 5.3 Cache-Line Separation

```c
volatile int ready;     // byte 0-3 of cache line 0
char _pad1[60];         // bytes 4-63 of cache line 0
char data[MSG_SIZE];    // bytes 0-63 of cache line 1
```

The `ready` flag and `data` buffer are on **separate cache lines**. Without this, the writer modifying `data` would invalidate the cache line holding `ready` on the reader's core, forcing a cache-line transfer even when the reader is only polling `ready`. This is the classic **false sharing** problem.

### 5.4 Expected Results

```
Shared Memory:  ~7.6M msgs/sec   (baseline)
Pipe:           ~1.7M msgs/sec   (~4.5x slower)
Unix Socket:    ~1.3M msgs/sec   (~5.8x slower)
TCP (localhost): ~1.1M msgs/sec   (~6.6x slower)
```

The hierarchy is consistent: each additional kernel abstraction layer adds measurable latency. TCP is slowest because it adds checksumming, sequence numbers, and congestion control state management on top of the socket buffer copy.

---

## 6. Node.js Backend Server

**File**: `server/index.js`

### 6.1 Role

The Express server is an **orchestration and visualization layer**. It does not implement IPC primitives itself (Node.js doesn't expose `shm_open`). Instead, it:

1. Compiles C programs on demand via `make`
2. Executes C binaries, capturing stdout
3. Returns structured JSON with output, explanations, and ASCII diagrams
4. Provides live Node.js IPC demos using `child_process.fork` and `net` module

### 6.2 C Program Orchestration

The `ensureBuilt()` function runs `make` in each C subdirectory before executing demos. For server/client pairs (unix socket, TCP, shared memory), the pattern is:

```
1. spawn(server)          — background, capture stdout
2. setTimeout(500ms)      — wait for server to bind
3. execSync(client)       — run client to completion, capture output
4. setTimeout(2000ms)     — wait for server graceful shutdown
5. server.kill(SIGTERM)   — cleanup
```

This sequencing is necessary because the C server must be listening before the client connects. The 500ms delay is empirical — enough for `bind` + `listen` on localhost.

### 6.3 Live Node.js IPC Demos

Three endpoints demonstrate IPC purely in Node.js:

**`/node-ipc/pipe`** — Uses `child_process.fork()`, which creates a child process with an IPC channel (a pipe under the hood). `process.send()` serializes to JSON, writes to the pipe; `process.on('message')` deserializes on the other side. The worker (`pipe_worker.js`) echoes back with its PID and timestamp.

**`/node-ipc/unix-socket`** — Creates a `net.createServer` listening on a filesystem path (`/tmp/ipc_node_demo.sock`). Sends 5 newline-delimited JSON messages, then `conn.end()`. The client accumulates data, splits on newlines.

**`/node-ipc/tcp`** — Same pattern but on TCP. Uses `server.listen(0, '127.0.0.1')` — port 0 tells the OS to assign an available ephemeral port, avoiding `EADDRINUSE` collisions. After binding, reads the assigned port with `server.address().port`.

### 6.4 Newline-Delimited JSON Protocol

Both Unix socket and TCP Node.js demos use **newline-delimited JSON** (NDJSON): each message is a JSON object followed by `\n`. The receiver splits on newlines to recover individual messages.

This solves TCP **message coalescing**: TCP is a byte stream, not a message stream. Multiple `write()` calls may arrive as a single `data` event. Without delimiters, the receiver can't tell where one message ends and the next begins.

### 6.5 API Surface

| Endpoint | Method | Description |
|----------|--------|-------------|
| `/` | GET | API overview with all endpoints |
| `/build` | GET | Compile all C programs |
| `/demos` | GET | List available demos with descriptions |
| `/demos/pipe` | GET | Execute C pipe demo |
| `/demos/unix-socket` | GET | Execute C Unix socket demo |
| `/demos/tcp-socket` | GET | Execute C TCP socket demo |
| `/demos/shared-memory` | GET | Execute C shared memory demo |
| `/benchmark` | GET | Run 100K-message benchmark |
| `/concepts` | GET | IPC theory and comparison tables |
| `/node-ipc/pipe` | GET | Live Node.js child_process.fork demo |
| `/node-ipc/unix-socket` | GET | Live Node.js Unix socket demo |
| `/node-ipc/tcp` | GET | Live Node.js TCP demo |

---

## 7. Build System

Root `Makefile` delegates to three subdirectory Makefiles:

```makefile
all:
	$(MAKE) -C shared_memory
	$(MAKE) -C message_passing
	$(MAKE) -C benchmark
```

Each subdirectory Makefile compiles with `gcc -Wall -Wextra -O2`. No external libraries — all IPC primitives are POSIX standard. On macOS, POSIX shared memory and semaphores are available without linking additional libraries (on Linux, you'd need `-lrt -lpthread`).

**Targets produced**:
- `shared_memory/writer`, `shared_memory/reader`
- `message_passing/pipe_demo`, `unix_socket_server`, `unix_socket_client`, `tcp_server`, `tcp_client`
- `benchmark/benchmark`

---

## 8. Data Flow Diagrams

### 8.1 Shared Memory — Zero-Copy After Setup

```
  Process A (Writer)               Process B (Reader)
  ┌─────────────────┐             ┌─────────────────┐
  │ Virtual: 0x5000 │             │ Virtual: 0x8000 │
  │ region->msg = X │             │ Y = region->msg │
  └────────┬────────┘             └────────┬────────┘
           │  store instruction             │  load instruction
           │  (no syscall)                  │  (no syscall)
           └──────────┐          ┌──────────┘
                      ▼          ▼
              ┌──────────────────────┐
              │  Physical Page       │
              │  (Single copy in RAM)│
              └──────────────────────┘
```

### 8.2 Pipe — Two Kernel Copies

```
  Parent Process                   Child Process
  ┌──────────┐                     ┌──────────┐
  │ write()  │                     │  read()  │
  └────┬─────┘                     └────┬─────┘
       │ ① syscall: user→kernel         │
       ▼                                │
  ┌────────────────────┐                │
  │ Kernel Pipe Buffer │                │
  │ (copy #1: user→ker)│                │
  └────────┬───────────┘                │
           │ ② copy #2: kernel→user     │
           └────────────────────────────┘
                                   data arrives
```

### 8.3 TCP Socket — Full Stack

```
  Sender                          Receiver
  ┌────────┐                      ┌────────┐
  │ send() │                      │ recv() │
  └───┬────┘                      └───┬────┘
      │ ① user→kernel copy            │
      ▼                               │
  ┌──────────────┐                    │
  │ Socket Buffer│                    │
  ├──────────────┤                    │
  │ TCP: seq#,   │                    │
  │   checksum   │                    │
  ├──────────────┤                    │
  │ IP: routing  │                    │
  ├──────────────┤                    │
  │ Loopback IF  │─────────────►┌──────────────┐
  └──────────────┘              │ TCP reassembly│
                                │ Checksum verify│
                                │ Socket Buffer │
                                └──────┬───────┘
                                       │ ② kernel→user copy
                                       └──────────────────┘
```

---

## 9. Synchronization Strategy

The project demonstrates two synchronization approaches, each appropriate for its context:

### 9.1 Semaphores (Demo Programs)

Used in `writer.c` / `reader.c` for the teaching demos. Named POSIX semaphores (`sem_open`) survive process restart and are visible across unrelated processes via the `/dev/shm` namespace.

**Trade-off**: Semaphores are clear and correct, but each `sem_wait`/`sem_post` is a syscall. For a teaching demo sending 10 messages with 100ms sleeps, this overhead is irrelevant.

### 9.2 Atomic Spin Lock (Benchmark)

Used in `benchmark.c` for the performance measurement. A single `volatile int ready` flag with GCC `__atomic_load_n` / `__atomic_store_n` using acquire/release memory ordering.

**Trade-off**: Zero syscalls in the hot path — this is what makes shared memory actually faster than pipes in the benchmark. But spin locks burn CPU cycles while waiting (100% core utilization during spin). This is acceptable for a benchmark where the producer and consumer are tightly coupled and on separate cores, but would waste resources in a real application with variable message rates.

### 9.3 Why Two Approaches?

The demo semaphores make the synchronization explicit and visible in output (writer waits, reader signals). The benchmark spin lock proves that shared memory's theoretical speed advantage is real — but only when you don't add syscall overhead in your sync mechanism. This was a deliberate lesson: **the wrong synchronization choice can completely negate shared memory's advantage**.

---

## 10. Serialization Trade-Offs

### Raw Struct Transfer (Pipe, Shared Memory)

The pipe demo and shared memory demos transfer C structs as raw bytes:
```c
write(pipefd[1], &msg, sizeof(msg));  // pipe
region->msg = data;                    // shared memory (store)
```

**Advantages**: Zero serialization overhead. The bytes in memory are the bytes transferred.

**Risks**:
- Struct layout must match exactly (same types, order, padding, alignment)
- Compiler version, flags (`-fpack-struct`, alignment pragmas) can silently change layout
- Endianness differences between hosts (relevant if shared memory is on a network filesystem — unlikely but possible)
- Adding/removing fields requires recompiling both sides simultaneously

### JSON Serialization (Socket Demos)

The Unix socket and TCP demos serialize to JSON:
```c
snprintf(msg, sizeof(msg),
    "{\"seq\":%d,\"type\":%d,\"value\":%.4f,\"text\":\"msg #%d\"}",
    i + 1, i % 3, (i + 1) * 2.236, i + 1);
```

**Advantages**: Human-readable, self-describing, tolerant of schema evolution (new fields don't break old readers), no struct layout dependency.

**Costs**: CPU time for formatting (`snprintf`) and parsing, larger payload size (JSON is verbose), string escaping edge cases.

This mirrors real-world practice: shared memory systems (database buffer pools, HFT engines) use binary formats; distributed systems (REST APIs, microservices) use serialized formats.

---

## 11. Pitfalls & Failure Modes

### 11.1 Stale Shared Memory / Semaphores

POSIX shared memory objects and named semaphores persist in the kernel after process exit. If a previous run crashed, the next run may find stale objects with wrong state. The writer handles this by calling `shm_unlink` and `sem_unlink` at startup — effectively a reset.

### 11.2 Struct Layout Mismatch

If `writer.c` and `reader.c` are compiled with different compilers or flags that change struct alignment, the reader will interpret bytes at wrong offsets. The data won't segfault — it will be **silently wrong**. The identical struct definition in both files is a hard requirement, not a convenience.

### 11.3 TCP Message Coalescing

TCP is a byte stream. Two `send("msg1")` + `send("msg2")` calls may arrive as one `recv("msg1msg2")`. The Node.js TCP demo solves this with newline-delimited JSON — each message ends with `\n`, and the receiver splits on newlines. The C TCP demos avoid this by using fixed-size messages with null terminators and timing-based separation (100ms sleep between sends).

### 11.4 Port Conflicts (EADDRINUSE)

The C TCP server uses `SO_REUSEADDR` to handle the TCP TIME_WAIT state. The Node.js TCP demo uses port 0 (OS-assigned ephemeral port) to avoid collisions entirely.

### 11.5 Unix Socket File Cleanup

Unix domain sockets create a filesystem path (e.g., `/tmp/ipc_demo.sock`). If the server crashes without `unlink()`, the next run fails on `bind()`. Both C and Node.js implementations unlink the path at startup before binding.

### 11.6 False Sharing

In the benchmark, `SpinSlot.ready` (4 bytes) and `SpinSlot.data` (64 bytes) are separated by 60 bytes of padding, ensuring they fall on different cache lines. Without this padding, writer modifications to `data` would invalidate the reader's cached copy of `ready`, causing unnecessary cache-line bouncing between cores and degrading performance by an order of magnitude.

---

## 12. Design Decisions Log

| Decision | Rationale |
|----------|-----------|
| Semaphores for demos, spin locks for benchmark | Semaphores are pedagogically clear; spin locks prove the performance hypothesis |
| JSON for socket demos, raw structs for pipe/shm | Mirrors real-world: local binary vs network serialized |
| 64-byte struct padding | Matches typical x86/ARM cache line size, prevents false sharing |
| Named semaphores (not unnamed) | Required for coordination between independent processes (not just threads) |
| `shm_unlink` at writer startup | Prevents stale state from crashed previous runs |
| Port 0 for Node.js TCP | Avoids EADDRINUSE; OS assigns available ephemeral port |
| Newline-delimited JSON for Node.js socket demos | Solves TCP stream coalescing problem |
| `execSync` for single-process demos, `spawn` for server/client pairs | Single binary can block; server must run in background while client connects |
| `SO_REUSEADDR` on C TCP server | Allows restart during TIME_WAIT without waiting 60s |
| `CLOCK_MONOTONIC` for timing | Not affected by NTP adjustments or wall-clock changes |
| `__ATOMIC_ACQUIRE`/`__ATOMIC_RELEASE` (not SEQ_CST) | Sufficient for single-producer/single-consumer; cheaper than full barrier |
| `INADDR_LOOPBACK` (not `INADDR_ANY`) | Security: benchmark/demo shouldn't accept connections from other machines |

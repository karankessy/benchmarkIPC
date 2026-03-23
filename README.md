# IPC Demo: Shared Memory vs Message Passing

A hands-on demo project showing how inter-process communication works at the system level. Includes C programs for low-level IPC mechanisms and a Node.js backend server to orchestrate and explore them.

## Engineering Documentation

- Authoritative engineering reference: [ENGINEERING.md](ENGINEERING.md)

## Project Structure

```
ipc/
├── shared_memory/          # POSIX shared memory demo (C)
│   ├── writer.c            # Creates shared memory, writes data
│   ├── reader.c            # Attaches to shared memory, reads data
│   └── Makefile
├── message_passing/        # Message passing demos (C)
│   ├── pipe_demo.c         # Pipe: parent→child unidirectional
│   ├── unix_socket_server.c # Unix domain socket server
│   ├── unix_socket_client.c # Unix domain socket client
│   ├── tcp_server.c        # TCP socket server (cross-host capable)
│   ├── tcp_client.c        # TCP socket client
│   └── Makefile
├── benchmark/              # Performance comparison
│   ├── benchmark.c         # 100K messages through each mechanism
│   └── Makefile
├── server/                 # Node.js backend
│   ├── index.js            # Express server with API endpoints
│   ├── workers/
│   │   └── pipe_worker.js  # Worker for Node.js pipe demo
│   └── package.json
├── Makefile                # Build everything
└── README.md
```

## Quick Start

### 1. Build C programs

```bash
make
```

### 2. Start the Node.js server

```bash
cd server
npm install
npm start
```

Server runs at `http://localhost:3000`

### 3. Explore the API

| Endpoint | What it does |
|---|---|
| `GET /` | API overview |
| `GET /concepts` | IPC concepts explained with diagrams |
| `GET /demos` | List all available demos |
| `GET /demos/pipe` | Run pipe demo — kernel copies data between parent/child |
| `GET /demos/unix-socket` | Run Unix socket demo — full-duplex, same host |
| `GET /demos/tcp-socket` | Run TCP socket demo — works across hosts |
| `GET /demos/shared-memory` | Run shared memory demo — no kernel per message |
| `GET /benchmark` | Performance benchmark: 100K messages through each mechanism |
| `GET /node-ipc/pipe` | Live Node.js pipe IPC demo |
| `GET /node-ipc/unix-socket` | Live Node.js Unix socket demo |
| `GET /node-ipc/tcp` | Live Node.js TCP demo |

## Running C Demos Manually

### Shared Memory

```bash
# Terminal 1: start writer (creates shared memory + semaphores)
cd shared_memory
./writer

# Terminal 2: start reader (attaches to same physical page)
cd shared_memory
./reader
```

Watch the virtual addresses — they'll differ, but both point to the same physical RAM.

### Pipe

```bash
cd message_passing
./pipe_demo
```

Single program that forks. Parent writes through pipe, child reads. Every message goes through the kernel.

### Unix Domain Socket

```bash
# Terminal 1
cd message_passing
./unix_socket_server

# Terminal 2
cd message_passing
./unix_socket_client
```

### TCP Socket

```bash
# Terminal 1
cd message_passing
./tcp_server

# Terminal 2
cd message_passing
./tcp_client
```

### Benchmark

```bash
cd benchmark
./benchmark
```

Sends 100,000 messages through each mechanism and compares throughput.

## Key Concepts Demonstrated

### Shared Memory
- `shm_open()` + `mmap()` maps the same physical page into two processes
- After setup, reads/writes are direct memory access — **no kernel involvement**
- Synchronization (semaphores) is the programmer's responsibility
- Struct layout must match exactly between processes
- **Same machine only**

### Message Passing
- Every `send()`/`write()` is a system call — kernel copies data
- Every `recv()`/`read()` is another system call — another copy
- Kernel handles synchronization (blocking read sleeps until data arrives)
- Serialization (JSON) handles layout/endianness differences
- **TCP works across machines** — the boundary shared memory can never cross

### The Trade-off

| | Shared Memory | Message Passing |
|---|---|---|
| Speed | Very fast | Slower |
| Kernel per message | No | Yes (2 copies) |
| Cross-host | Never | Yes (TCP) |
| Synchronization | Manual | Kernel helps |
| Data layout | Must match exactly | Serialization handles it |

## Requirements

- macOS or Linux
- GCC (or Clang)
- Node.js 18+
- Make

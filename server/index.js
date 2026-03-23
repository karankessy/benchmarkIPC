const express = require("express");
const { execSync, spawn } = require("child_process");
const path = require("path");
const net = require("net");
const fs = require("fs");

const app = express();
const PORT = 3000;

const ROOT = path.resolve(__dirname, "..");

// ─── API Routes ───────────────────────────────────────────────

app.get("/", (req, res) => {
  res.json({
    title: "IPC Demo Server",
    description:
      "Demonstrates Shared Memory vs Message Passing IPC mechanisms",
    endpoints: {
      "GET /demos": "List all available demos",
      "GET /demos/pipe": "Run pipe (message passing) demo",
      "GET /demos/unix-socket": "Run Unix domain socket demo",
      "GET /demos/tcp-socket": "Run TCP socket demo",
      "GET /demos/shared-memory": "Run shared memory demo",
      "GET /benchmark": "Run performance benchmark comparing all mechanisms",
      "GET /concepts": "Explain IPC concepts with diagrams",
      "GET /node-ipc/pipe": "Live Node.js pipe demo",
      "GET /node-ipc/unix-socket": "Live Node.js Unix socket demo",
      "GET /node-ipc/tcp": "Live Node.js TCP demo",
    },
  });
});

// ─── Build C programs ─────────────────────────────────────────

function ensureBuilt() {
  const dirs = ["shared_memory", "message_passing", "benchmark"];
  const results = {};
  for (const dir of dirs) {
    try {
      execSync("make", { cwd: path.join(ROOT, dir), timeout: 10000 });
      results[dir] = "built";
    } catch (e) {
      results[dir] = `build failed: ${e.message}`;
    }
  }
  return results;
}

app.get("/build", (req, res) => {
  const results = ensureBuilt();
  res.json({ status: "build complete", results });
});

// ─── List demos ───────────────────────────────────────────────

app.get("/demos", (req, res) => {
  res.json({
    demos: [
      {
        name: "pipe",
        type: "message_passing",
        description:
          "Unidirectional byte stream. Parent writes, child reads. Kernel copies data.",
        endpoint: "/demos/pipe",
      },
      {
        name: "unix-socket",
        type: "message_passing",
        description:
          "Full-duplex local socket. Same host only. Kernel copies data per message.",
        endpoint: "/demos/unix-socket",
      },
      {
        name: "tcp-socket",
        type: "message_passing",
        description:
          "TCP socket — works across hosts. Extra TCP/IP stack overhead.",
        endpoint: "/demos/tcp-socket",
      },
      {
        name: "shared-memory",
        type: "shared_memory",
        description:
          "Both processes map same physical page. No kernel after setup. Fastest.",
        endpoint: "/demos/shared-memory",
      },
      {
        name: "benchmark",
        type: "comparison",
        description:
          "Quantitative comparison of all 4 mechanisms: 100K messages each.",
        endpoint: "/benchmark",
      },
    ],
  });
});

// ─── Run C demo and capture output ───────────────────────────

function runCProgram(cwd, command, args = [], timeout = 15000) {
  return new Promise((resolve) => {
    try {
      const result = execSync(`${command} ${args.join(" ")}`, {
        cwd,
        timeout,
        encoding: "utf-8",
        env: { ...process.env },
      });
      resolve({ success: true, output: result });
    } catch (e) {
      resolve({
        success: false,
        output: e.stdout || "",
        error: e.stderr || e.message,
      });
    }
  });
}

// ─── Pipe Demo ────────────────────────────────────────────────

app.get("/demos/pipe", async (req, res) => {
  ensureBuilt();
  const result = await runCProgram(
    path.join(ROOT, "message_passing"),
    "./pipe_demo"
  );
  res.json({
    demo: "Pipe (Message Passing)",
    mechanism: "pipe()",
    how_it_works: [
      "pipe() creates a unidirectional kernel buffer",
      "Parent calls write() → system call → kernel copies to pipe buffer",
      "Child calls read() → system call → kernel copies from pipe buffer",
      "TWO kernel copies per message. TWO context switches.",
      "Kernel handles synchronization: read() blocks until data available",
    ],
    diagram: [
      "Parent process",
      "  |",
      "  | write() — syscall into kernel",
      "  v",
      "+------ Kernel Pipe Buffer ------+",
      "  |",
      "  | read() — syscall into kernel",
      "  v",
      "Child process",
    ],
    ...result,
  });
});

// ─── Unix Socket Demo ─────────────────────────────────────────

app.get("/demos/unix-socket", async (req, res) => {
  ensureBuilt();

  // Start server in background
  const server = spawn("./unix_socket_server", [], {
    cwd: path.join(ROOT, "message_passing"),
  });

  let serverOutput = "";
  server.stdout.on("data", (d) => (serverOutput += d.toString()));
  server.stderr.on("data", (d) => (serverOutput += d.toString()));

  // Wait for server to be ready
  await new Promise((r) => setTimeout(r, 500));

  // Run client
  const clientResult = await runCProgram(
    path.join(ROOT, "message_passing"),
    "./unix_socket_client"
  );

  // Wait for server to finish
  await new Promise((r) => setTimeout(r, 2000));
  server.kill("SIGTERM");

  res.json({
    demo: "Unix Domain Socket (Message Passing)",
    mechanism: "socket(AF_UNIX, SOCK_STREAM)",
    how_it_works: [
      "Uses filesystem path instead of IP:port",
      "Full-duplex: both sides can send and receive",
      "Kernel copies data between address spaces per send/recv",
      "Serialized data (JSON) — no struct layout issues",
      "Blocking recv() — kernel puts process to sleep until data arrives",
    ],
    diagram: [
      "Server process",
      "  | send() — syscall",
      "  v",
      "+-- Kernel Socket Buffer --+",
      "  | recv() — syscall",
      "  v",
      "Client process",
      "",
      "(Full duplex — arrows go both ways)",
    ],
    server_output: serverOutput,
    client: clientResult,
  });
});

// ─── TCP Socket Demo ──────────────────────────────────────────

app.get("/demos/tcp-socket", async (req, res) => {
  ensureBuilt();

  const server = spawn("./tcp_server", [], {
    cwd: path.join(ROOT, "message_passing"),
  });

  let serverOutput = "";
  server.stdout.on("data", (d) => (serverOutput += d.toString()));
  server.stderr.on("data", (d) => (serverOutput += d.toString()));

  await new Promise((r) => setTimeout(r, 500));

  const clientResult = await runCProgram(
    path.join(ROOT, "message_passing"),
    "./tcp_client"
  );

  await new Promise((r) => setTimeout(r, 2000));
  server.kill("SIGTERM");

  res.json({
    demo: "TCP Socket (Message Passing — Cross-Host Capable)",
    mechanism: "socket(AF_INET, SOCK_STREAM)",
    how_it_works: [
      "Same API as Unix sockets but uses IP addresses",
      "Extra overhead: TCP/IP stack (checksums, sequencing, flow control)",
      "Works across machines — THE key advantage over shared memory",
      "Localhost loopback shortcuts the NIC but still has TCP overhead",
      "This is what distributed systems (microservices, gRPC) are built on",
    ],
    diagram: [
      "Process A (Host 1)",
      "  | send()",
      "  v",
      "Kernel → TCP/IP Stack → Network → TCP/IP Stack → Kernel",
      "  | recv()",
      "  v",
      "Process B (Host 2... or same host for localhost)",
    ],
    the_boundary:
      "Shared memory requires same physical machine. TCP doesn't. That's the fundamental divide.",
    server_output: serverOutput,
    client: clientResult,
  });
});

// ─── Shared Memory Demo ──────────────────────────────────────

app.get("/demos/shared-memory", async (req, res) => {
  ensureBuilt();

  const writer = spawn("./writer", [], {
    cwd: path.join(ROOT, "shared_memory"),
  });

  let writerOutput = "";
  writer.stdout.on("data", (d) => (writerOutput += d.toString()));
  writer.stderr.on("data", (d) => (writerOutput += d.toString()));

  // Wait for writer to set up shared memory
  await new Promise((r) => setTimeout(r, 500));

  const readerResult = await runCProgram(
    path.join(ROOT, "shared_memory"),
    "./reader"
  );

  await new Promise((r) => setTimeout(r, 2000));
  writer.kill("SIGTERM");

  res.json({
    demo: "Shared Memory (Direct Memory Access)",
    mechanism: "shm_open() + mmap()",
    how_it_works: [
      "Kernel maps same PHYSICAL page into both processes",
      "Writer at virtual 0x5000, reader at virtual 0x8000 → same RAM",
      "After setup: reads/writes go directly to RAM. No syscalls.",
      "Synchronization is YOUR problem (semaphores used here)",
      "Struct layout MUST match exactly or data silently corrupts",
    ],
    diagram: [
      "+--- Process A ---+     +--- Process B ---+",
      "| Virtual: 0x5000 |     | Virtual: 0x8000 |",
      "|        \\        |     |        /        |",
      "|         \\       |     |       /         |",
      "+-------- \\ ------+     +------/ ---------+",
      "           \\                  /",
      "            v                v",
      "     +-- Same Physical Page --+",
      "     |   (Single copy in RAM) |",
      "     +------------------------+",
    ],
    dangers: [
      "Race conditions without proper synchronization",
      "False sharing (different vars on same cache line → perf cliff)",
      "Struct layout mismatch → silent data corruption",
      "Same machine only — can never cross host boundaries",
    ],
    writer_output: writerOutput,
    reader: readerResult,
  });
});

// ─── Benchmark ────────────────────────────────────────────────

app.get("/benchmark", async (req, res) => {
  ensureBuilt();
  const result = await runCProgram(
    path.join(ROOT, "benchmark"),
    "./benchmark",
    [],
    60000
  );
  res.json({
    demo: "Performance Benchmark",
    description:
      "100,000 messages × 64 bytes through each IPC mechanism",
    what_to_look_for: [
      "Shared memory is fastest — no kernel per message",
      "Pipe involves kernel copies but is simple",
      "Unix socket adds socket buffer management overhead",
      "TCP adds TCP/IP stack processing on top of everything",
      "Speed ratios show the concrete cost of kernel involvement",
    ],
    ...result,
  });
});

// ─── Concepts Endpoint ────────────────────────────────────────

app.get("/concepts", (req, res) => {
  res.json({
    title: "IPC Concepts: Shared Memory vs Message Passing",
    process_isolation: {
      explanation:
        "Each process has private virtual address space. Process A can't touch Process B's memory. The kernel enforces this. IPC is how they cooperate despite isolation.",
    },
    shared_memory: {
      how: "Kernel maps same physical page into both processes' virtual address spaces",
      speed: "Very fast — no kernel after setup, just load/store instructions",
      sync: "Manual: mutexes, semaphores, atomic ops. YOUR responsibility.",
      pitfalls: [
        "Struct layout must match exactly (padding, alignment, endianness)",
        "Race conditions without proper sync",
        "False sharing (cache line bouncing) kills performance",
        "Same machine only",
      ],
      use_cases: [
        "Database buffer pools",
        "High-frequency trading (microseconds matter)",
        "Same-host high-throughput processing",
      ],
    },
    message_passing: {
      how: "Kernel copies data between address spaces via system calls",
      speed: "Slower — 2 copies + 2 context switches per message",
      sync: "Kernel handles it: blocking recv() sleeps until data arrives",
      advantages: [
        "Serialization handles layout/endianness differences",
        "Works across hosts (TCP)",
        "Simpler to reason about — no shared mutable state",
      ],
      mechanisms: {
        pipes: "Unidirectional byte stream. Parent ↔ child.",
        unix_sockets:
          "Full-duplex, same host. Like TCP without network overhead.",
        tcp_sockets:
          "Full-duplex, cross-host. What distributed systems use.",
      },
      use_cases: [
        "Microservices (HTTP, gRPC)",
        "Message queues",
        "Any distributed system",
      ],
    },
    comparison_table: {
      headers: [
        "Feature",
        "Shared Memory",
        "Message Passing",
      ],
      rows: [
        ["Speed", "Very Fast", "Slower"],
        ["Kernel Involvement", "Setup Only", "Every Message"],
        ["Cross-Host", "No", "Yes"],
        ["Synchronization", "Manual", "Often Simpler"],
        ["Data Layout", "Must Match Exactly", "Serialization Helps"],
        ["Complexity", "High", "Moderate"],
      ],
    },
    decision: {
      use_shared_memory_when:
        "Same machine, need every microsecond, willing to manage sync + layout",
      use_message_passing_when:
        "Cross-host possible, want version tolerance, prefer simplicity",
      building_distributed:
        "Message passing isn't optional — it's just what distributed systems are",
    },
  });
});

// ─── Live Node.js IPC Demos ───────────────────────────────────

// Demo: Node.js pipe (child_process)
app.get("/node-ipc/pipe", (req, res) => {
  const { fork: forkChild } = require("child_process");
  const workerPath = path.join(__dirname, "workers", "pipe_worker.js");

  // Ensure worker exists
  if (!fs.existsSync(workerPath)) {
    return res.json({
      demo: "Node.js Pipe IPC",
      note: "Worker file created on server start. Restart server.",
    });
  }

  const messages = [];
  const child = forkChild(workerPath, [], { silent: true });

  const startTime = process.hrtime.bigint();

  let count = 0;
  const total = 10;

  child.on("message", (msg) => {
    messages.push({
      direction: "child → parent",
      data: msg,
      elapsed_us: Number(process.hrtime.bigint() - startTime) / 1000,
    });
    count++;
    if (count >= total) {
      child.kill();
      const elapsed = Number(process.hrtime.bigint() - startTime) / 1e6;
      res.json({
        demo: "Node.js Pipe IPC (child_process.fork)",
        mechanism:
          "Node fork() creates a child with an IPC channel (pipe under the hood)",
        how_it_works: [
          "process.send() serializes to JSON → writes to pipe",
          "Kernel copies from parent → pipe buffer → child",
          "child.on('message') deserializes JSON on the other side",
          "Convenient but has serialization + kernel copy overhead",
        ],
        messages,
        elapsed_ms: elapsed.toFixed(2),
      });
    }
  });

  // Send messages to child
  for (let i = 0; i < total; i++) {
    child.send({ seq: i + 1, type: i % 3, text: `Node pipe msg #${i + 1}` });
  }
});

// Demo: Node.js Unix socket — server sends, client receives
app.get("/node-ipc/unix-socket", (req, res) => {
  const SOCK = "/tmp/ipc_node_demo.sock";
  try { fs.unlinkSync(SOCK); } catch {}

  const events = [];
  const startTime = process.hrtime.bigint();
  const TOTAL = 5;

  const server = net.createServer((conn) => {
    // Server sends TOTAL newline-delimited JSON messages
    for (let i = 0; i < TOTAL; i++) {
      const msg = JSON.stringify({ seq: i + 1, text: `Unix socket msg #${i + 1}` }) + "\n";
      conn.write(msg);
      events.push({
        direction: "server → client",
        data: msg.trim(),
        elapsed_us: Number(process.hrtime.bigint() - startTime) / 1000,
      });
    }
    conn.end();
  });

  server.on("error", (err) => {
    if (!res.headersSent) {
      res.status(500).json({ error: `Unix socket error: ${err.message}` });
    }
  });

  server.listen(SOCK, () => {
    let received = "";
    const client = net.connect({ path: SOCK });
    client.on("data", (d) => { received += d.toString(); });
    client.on("end", () => {
      client.destroy();
      server.close();
      try { fs.unlinkSync(SOCK); } catch {}
      const elapsed = Number(process.hrtime.bigint() - startTime) / 1e6;
      const recvMsgs = received.trim().split("\n").filter(Boolean);
      for (const m of recvMsgs) {
        events.push({ direction: "client received", data: m });
      }
      res.json({
        demo: "Node.js Unix Domain Socket",
        mechanism: "net.createServer with path (AF_UNIX under the hood)",
        how_it_works: [
          "Server listens on a filesystem path, not IP:port",
          "Client connects via net.connect({ path })",
          "Full duplex — both sides can send/receive",
          "Kernel copies data per write/read",
        ],
        events,
        elapsed_ms: elapsed.toFixed(2),
      });
    });
  });
});

// Demo: Node.js TCP — server sends, client receives
app.get("/node-ipc/tcp", (req, res) => {
  const events = [];
  const startTime = process.hrtime.bigint();
  const TOTAL = 5;

  const server = net.createServer((conn) => {
    for (let i = 0; i < TOTAL; i++) {
      const msg = JSON.stringify({ seq: i + 1, text: `TCP msg #${i + 1}` }) + "\n";
      conn.write(msg);
      events.push({
        direction: "server → client",
        data: msg.trim(),
        elapsed_us: Number(process.hrtime.bigint() - startTime) / 1000,
      });
    }
    conn.end();
  });

  server.on("error", (err) => {
    if (!res.headersSent) {
      res.status(500).json({ error: `TCP server error: ${err.message}` });
    }
  });

  server.listen(0, "127.0.0.1", () => {
    const assignedPort = server.address().port;
    let received = "";
    const client = net.connect({ port: assignedPort, host: "127.0.0.1" });
    client.on("data", (d) => { received += d.toString(); });
    client.on("end", () => {
      client.destroy();
      server.close();
      const elapsed = Number(process.hrtime.bigint() - startTime) / 1e6;
      const recvMsgs = received.trim().split("\n").filter(Boolean);
      for (const m of recvMsgs) {
        events.push({ direction: "client received", data: m });
      }
      res.json({
        demo: "Node.js TCP Socket",
        mechanism: "net.createServer on TCP port",
        how_it_works: [
          "Server listens on 127.0.0.1:port (OS picks available port)",
          "Client connects via net.connect({ port, host })",
          "Same API as Unix socket but with TCP/IP stack overhead",
          "Change host to a remote IP → distributed IPC. Shared memory can never do this.",
        ],
        cross_host_note:
          "Change '127.0.0.1' to a remote IP and this becomes distributed IPC. Shared memory can never do this.",
        events,
        elapsed_ms: elapsed.toFixed(2),
      });
    });
  });
});

// ─── Start ────────────────────────────────────────────────────

app.listen(PORT, () => {
  console.log(`\n🚀 IPC Demo Server running at http://localhost:${PORT}\n`);
  console.log("Endpoints:");
  console.log("  GET /              — API overview");
  console.log("  GET /demos         — List all demos");
  console.log("  GET /demos/pipe    — Run pipe demo (C)");
  console.log("  GET /demos/unix-socket — Run Unix socket demo (C)");
  console.log("  GET /demos/tcp-socket  — Run TCP socket demo (C)");
  console.log("  GET /demos/shared-memory — Run shared memory demo (C)");
  console.log("  GET /benchmark     — Run performance benchmark");
  console.log("  GET /concepts      — IPC concepts explained");
  console.log("  GET /node-ipc/pipe — Live Node.js pipe demo");
  console.log("  GET /node-ipc/unix-socket — Live Node.js Unix socket demo");
  console.log("  GET /node-ipc/tcp  — Live Node.js TCP demo");
  console.log("\nTip: Run /build first to compile C programs, or they auto-build on first demo run.\n");
});

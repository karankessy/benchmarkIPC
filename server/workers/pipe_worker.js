/*
 * Pipe Worker — used by the Node.js pipe demo
 *
 * Receives messages from parent via IPC channel (pipe),
 * processes them, and sends results back.
 */

process.on("message", (msg) => {
  // Echo back with processing info
  process.send({
    original: msg,
    processed_by: `Worker PID ${process.pid}`,
    timestamp: Date.now(),
  });
});

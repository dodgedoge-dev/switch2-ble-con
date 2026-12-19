// Reproducible WebSocket input throughput benchmark for switch2-ble-con.
// Requires Node.js v22+ (built-in fetch and WebSocket) and an active Switch 2 connection.
//
// Usage:
//   node examples/node/benchmark_ws_input.mjs [--server http://127.0.0.1:8720] [--duration 10] [--hz 200] [--lease-ms 200]

const DEFAULT_SERVER = process.env.SWITCH2CON_SERVER || "http://127.0.0.1:8720";

function printUsage() {
  console.log(
    "Usage: node examples/node/benchmark_ws_input.mjs [options]\n\n" +
    "Options:\n" +
    `  --server <url>     Server base URL (default: ${DEFAULT_SERVER})\n` +
    "  --duration <sec>   Stream duration in seconds (default: 10)\n" +
    "  --hz <rate>        Target WebSocket send rate in Hz (default: 200)\n" +
    "  --lease-ms <ms>    Input Lease duration 50..600 ms (default: 200)\n" +
    "  --sample-sec <sec> Sample diagnostics periodically every N seconds (default: 0)\n" +
    "  --source <name>    Source label for diagnostics (default: ws-benchmark)\n" +
    "  -h, --help         Show this help message"
  );
}

function parseArgs(argv) {
  const opts = {
    server: DEFAULT_SERVER,
    durationSec: 10,
    hz: 200,
    leaseMs: 200,
    sampleSec: 0,
    source: "ws-benchmark",
  };

  for (let i = 0; i < argv.length; i++) {
    const arg = argv[i];
    if (arg === "-h" || arg === "--help") {
      printUsage();
      process.exit(0);
    }
    const next = argv[++i];
    if (next === undefined) {
      throw new Error(`Missing value for option ${arg}`);
    }
    switch (arg) {
      case "--server":
        opts.server = next;
        break;
      case "--duration":
        opts.durationSec = Number(next);
        break;
      case "--hz":
        opts.hz = Number(next);
        break;
      case "--lease-ms":
        opts.leaseMs = Number(next);
        break;
      case "--sample-sec":
        opts.sampleSec = Number(next);
        break;
      case "--source":
        opts.source = next;
        break;
      default:
        throw new Error(`Unknown option: ${arg}`);
    }
  }

  if (!Number.isFinite(opts.durationSec) || opts.durationSec <= 0) {
    throw new Error("--duration must be a positive number.");
  }
  if (!Number.isFinite(opts.hz) || opts.hz <= 0) {
    throw new Error("--hz must be a positive number.");
  }
  if (!Number.isInteger(opts.leaseMs) || opts.leaseMs < 50 || opts.leaseMs > 600) {
    throw new Error("--lease-ms must be an integer from 50 through 600.");
  }
  if (!Number.isFinite(opts.sampleSec) || opts.sampleSec < 0) {
    throw new Error("--sample-sec must be a non-negative number.");
  }
  if (!opts.source) {
    throw new Error("--source must not be empty.");
  }
  return opts;
}

async function getJson(baseUrl, path) {
  const url = new URL(path, baseUrl);
  const res = await fetch(url);
  const body = await res.json();
  if (!res.ok || body.ok === false) {
    const msg = body?.error?.message || `HTTP ${res.status}`;
    throw new Error(`${url.pathname} failed: ${msg}`);
  }
  return body;
}

function openWebSocket(wsUrl) {
  return new Promise((resolve, reject) => {
    const ws = new WebSocket(wsUrl);
    const onOpen = () => {
      ws.removeEventListener("error", onError);
      resolve(ws);
    };
    const onError = (err) => {
      ws.removeEventListener("open", onOpen);
      reject(new Error(`WebSocket connection failed: ${err?.message || "connection error"}`));
    };
    ws.addEventListener("open", onOpen, { once: true });
    ws.addEventListener("error", onError, { once: true });
  });
}

function closeWebSocket(ws) {
  return new Promise((resolve) => {
    if (ws.readyState === WebSocket.CLOSED) {
      resolve();
      return;
    }
    ws.addEventListener("close", () => resolve(), { once: true });
    ws.close();
  });
}

function percentile(sorted, p) {
  if (!sorted.length) return 0;
  const idx = Math.min(sorted.length - 1, Math.floor((p / 100) * sorted.length));
  return Number(sorted[idx].toFixed(3));
}

async function waitUntil(targetMs) {
  for (;;) {
    const remaining = targetMs - performance.now();
    if (remaining <= 0) {
      return;
    }
    if (remaining >= 20) {
      await new Promise((resolve) => setTimeout(resolve, Math.floor(remaining) - 16));
    } else {
      // Yield via setImmediate to avoid Windows 15.625 ms setTimeout quantization while keeping I/O responsive.
      await new Promise((resolve) => setImmediate(resolve));
    }
  }
}

async function main() {
  const opts = parseArgs(process.argv.slice(2));
  const serverUrl = new URL(opts.server);

  const status = await getJson(serverUrl, "/api/v1/status");
  if (!status.inputReady) {
    throw new Error(
      `Switch 2 is not inputReady (state=${status.state}). Connect first with 'switch2con connect --wait' or 'switch2con wake --wait'.`
    );
  }

  const wsUrl = new URL("/ws/v1/input?neutralOnClose=true", serverUrl);
  wsUrl.protocol = serverUrl.protocol === "https:" ? "wss:" : "ws:";

  const totalFrames = Math.max(1, Math.round(opts.durationSec * opts.hz));
  const intervalMs = 1000 / opts.hz;

  const before = await getJson(serverUrl, "/api/v1/diagnostics");
  const ws = await openWebSocket(wsUrl);

  let streamError = null;
  ws.addEventListener("error", (err) => {
    streamError = new Error(`WebSocket error during stream: ${err?.message || "unknown"}`);
  });

  const startMs = performance.now();
  let streamEndMs = startMs;
  let framesSent = 0;
  const sendTimes = new Float64Array(totalFrames);
  const samples = [];
  let prevSample = before;
  let prevSampleTime = startMs;
  let nextSampleAt = opts.sampleSec > 0 ? startMs + opts.sampleSec * 1000 : Infinity;

  try {
    for (let i = 0; i < totalFrames; i++) {
      if (streamError) {
        throw streamError;
      }
      if (ws.readyState !== WebSocket.OPEN) {
        throw new Error(`WebSocket closed unexpectedly after ${framesSent} frames.`);
      }
      // Alternate +/-1 on leftStick.x so every frame updates the report while staying near center.
      ws.send(JSON.stringify({
        type: "input",
        seq: i + 1,
        source: opts.source,
        leaseMs: opts.leaseMs,
        leftStick: { x: i % 2 === 0 ? 1 : -1, y: 0 },
      }));
      const now = performance.now();
      sendTimes[i] = now;
      framesSent++;

      if (now >= nextSampleAt) {
        const snap = await getJson(serverUrl, "/api/v1/diagnostics");
        const snapAt = performance.now();
        const dtSec = (snapAt - prevSampleTime) / 1000;
        const dNotifies = snap.inputNotifyCount - prevSample.inputNotifyCount;
        const dAclOut = snap.aclOutCount - prevSample.aclOutCount;
        samples.push({
          tSec: Number(((snapAt - startMs) / 1000).toFixed(2)),
          dtSec: Number(dtSec.toFixed(3)),
          deltaNotifies: dNotifies,
          effectiveHz: Number((dtSec > 0 ? dNotifies / dtSec : 0).toFixed(1)),
          deltaAclOut: dAclOut,
          aclPerNotify: Number((dNotifies > 0 ? dAclOut / dNotifies : 0).toFixed(2)),
          inputReady: snap.inputReady,
          intervalUnits: snap.actualIntervalUnits,
          intervalMs: snap.actualIntervalMs,
          fastIntervalOk: snap.fastIntervalOk,
          stackErrorCount: snap.stackErrorCount,
          rumbleOverflowCount: snap.rumbleOverflowCount,
        });
        prevSample = snap;
        prevSampleTime = snapAt;
        nextSampleAt = startMs + (samples.length + 1) * opts.sampleSec * 1000;
      }

      if (i + 1 < totalFrames) {
        await waitUntil(startMs + (i + 1) * intervalMs);
      }
    }
    streamEndMs = performance.now();

    // Allow the final in-flight GATT notification to complete before sampling diagnostics.
    await waitUntil(streamEndMs + 30);
  } finally {
    if (streamEndMs === startMs) {
      streamEndMs = performance.now();
    }
    let after = null;
    try {
      after = await getJson(serverUrl, "/api/v1/diagnostics");
    } catch {
      // Preserve any original stream error thrown inside the try block.
    }
    await closeWebSocket(ws);

    if (after) {
      if (opts.sampleSec > 0 && (streamEndMs - prevSampleTime) >= 500) {
        const dtSec = (streamEndMs - prevSampleTime) / 1000;
        const dNotifies = after.inputNotifyCount - prevSample.inputNotifyCount;
        const dAclOut = after.aclOutCount - prevSample.aclOutCount;
        samples.push({
          tSec: Number(((streamEndMs - startMs) / 1000).toFixed(2)),
          dtSec: Number(dtSec.toFixed(3)),
          deltaNotifies: dNotifies,
          effectiveHz: Number((dtSec > 0 ? dNotifies / dtSec : 0).toFixed(1)),
          deltaAclOut: dAclOut,
          aclPerNotify: Number((dNotifies > 0 ? dAclOut / dNotifies : 0).toFixed(2)),
          inputReady: after.inputReady,
          intervalUnits: after.actualIntervalUnits,
          intervalMs: after.actualIntervalMs,
          fastIntervalOk: after.fastIntervalOk,
          stackErrorCount: after.stackErrorCount,
          rumbleOverflowCount: after.rumbleOverflowCount,
        });
      }

      const deltas = [];
      for (let i = 1; i < framesSent; i++) {
        deltas.push(sendTimes[i] - sendTimes[i - 1]);
      }
      deltas.sort((a, b) => a - b);

      const elapsedSec = (streamEndMs - startMs) / 1000;
      const deltaNotifies = after.inputNotifyCount - before.inputNotifyCount;
      const deltaAclOut = after.aclOutCount - before.aclOutCount;
      const effectiveHz = elapsedSec > 0 ? deltaNotifies / elapsedSec : 0;
      const aclPerNotify = deltaNotifies > 0 ? deltaAclOut / deltaNotifies : 0;

      console.log(JSON.stringify({
        server: serverUrl.origin,
        targetDurationSec: opts.durationSec,
        targetHz: opts.hz,
        framesSent,
        elapsedSec: Number(elapsedSec.toFixed(3)),
        actualSendHz: Number((elapsedSec > 0 ? framesSent / elapsedSec : 0).toFixed(1)),
        clientIntervalMs: {
          min: Number((deltas[0] ?? 0).toFixed(3)),
          p50: percentile(deltas, 50),
          p95: percentile(deltas, 95),
          p99: percentile(deltas, 99),
          max: Number((deltas[deltas.length - 1] ?? 0).toFixed(3)),
        },
        inputNotifyCountBefore: before.inputNotifyCount,
        inputNotifyCountAfter: after.inputNotifyCount,
        deltaInputNotifies: deltaNotifies,
        connectionInputNotifyCountBefore: before.connectionInputNotifyCount,
        connectionInputNotifyCountAfter: after.connectionInputNotifyCount,
        effectiveHz: Number(effectiveHz.toFixed(1)),
        aclOutCountBefore: before.aclOutCount,
        aclOutCountAfter: after.aclOutCount,
        deltaAclOut,
        aclPerNotify: Number(aclPerNotify.toFixed(2)),
        actualIntervalMs: after.actualIntervalMs,
        actualIntervalUnits: after.actualIntervalUnits,
        fastIntervalOk: after.fastIntervalOk,
        inputReadyAfter: after.inputReady,
        stackErrorCount: after.stackErrorCount,
        rumbleOverflowCount: after.rumbleOverflowCount,
        samples: samples.length ? samples : undefined,
      }, null, 2));
    }
  }
}

main().catch((err) => {
  console.error(err.message || err);
  process.exit(1);
});

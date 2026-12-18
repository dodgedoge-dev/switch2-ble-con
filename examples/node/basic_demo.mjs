// Minimal Node.js (v18+/v22+) demo for switch2-ble-con resident server.

const BASE = "http://127.0.0.1:8720";

async function postJson(path, body = {}) {
  const res = await fetch(`${BASE}${path}`, {
    method: "POST",
    headers: { "Content-Type": "application/json" },
    body: JSON.stringify(body),
  });
  return res.json();
}

async function main() {
  console.log("Waking / connecting Switch 2...");
  const status = await postJson("/api/v1/wake", { waitForReady: true, timeoutMs: 20000 });
  console.log("Connected:", status);

  const events = new WebSocket("ws://127.0.0.1:8720/ws/v1/events?topics=state,rumble");
  events.onmessage = (ev) => {
    const msg = JSON.parse(ev.data);
    if (msg.type === "rumble") {
      console.log("Rumble:", msg.events);
    }
  };

  await postJson("/api/v1/input", {
    buttons: { A: true },
    leaseMs: 250,
    source: "node-demo",
  });
  await new Promise((r) => setTimeout(r, 150));
  await postJson("/api/v1/input/neutral");
  events.close();
}

main().catch((err) => {
  console.error(err);
  process.exit(1);
});

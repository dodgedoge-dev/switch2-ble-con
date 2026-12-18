"""Minimal Python demo for switch2-ble-con resident server."""
import json
import time
import urllib.request


BASE_URL = "http://127.0.0.1:8720"


def post_json(path: str, payload: dict) -> dict:
    data = json.dumps(payload).encode("utf-8")
    req = urllib.request.Request(
        f"{BASE_URL}{path}",
        data=data,
        headers={"Content-Type": "application/json"},
        method="POST",
    )
    with urllib.request.urlopen(req, timeout=35) as resp:
        return json.loads(resp.read().decode("utf-8"))


def main() -> None:
    print("Connecting / waking Switch 2...")
    status = post_json("/api/v1/connect", {"wakeConsole": True, "waitForReady": True, "timeoutMs": 30000})
    print("Status:", status)

    print("Pressing A for 150ms (with 250ms lease fail-safe)...")
    post_json("/api/v1/input", {"buttons": {"A": True}, "leaseMs": 250, "source": "python-demo"})
    time.sleep(0.15)
    post_json("/api/v1/input/neutral", {})
    print("Done.")


if __name__ == "__main__":
    main()

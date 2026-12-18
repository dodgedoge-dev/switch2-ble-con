#include "http_ws_client.h"
#include "mock_session.h"
#include "server.h"

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <string>
#include <thread>

#define CHECK(expr)                                                                        \
  do {                                                                                     \
    if (!(expr)) {                                                                         \
      std::cerr << "CHECK failed at " << __FILE__ << ":" << __LINE__ << ": " #expr << '\n'; \
      std::exit(1);                                                                        \
    }                                                                                      \
  } while (false)

int main() {
  switch2con::MockSession session;
  switch2con::Server server(session, switch2con::ServerConfig{"127.0.0.1", 0});
  server.start_async();
  const std::uint16_t port = server.bound_port();
  CHECK(port != 0);

  const std::string base = "http://127.0.0.1:" + std::to_string(port);

  // 1. Health check & Web GUI routes
  {
    const auto r = switch2con::http_request("GET", base + "/api/v1/health");
    CHECK(r.transport_error.empty());
    CHECK(r.status_code == 200);
    const auto j = nlohmann::json::parse(r.body);
    CHECK(j["ok"] == true);
    CHECK(j["service"] == "switch2con");

    const auto gui_root = switch2con::http_request("GET", base + "/");
    CHECK(gui_root.transport_error.empty());
    CHECK(gui_root.status_code == 200);
    CHECK(gui_root.body.find("<!DOCTYPE html>") != std::string::npos);
    CHECK(gui_root.body.find("id=\"gamepad-select\"") != std::string::npos);

    const auto gui_alias = switch2con::http_request("GET", base + "/gui");
    CHECK(gui_alias.transport_error.empty());
    CHECK(gui_alias.status_code == 200);
    CHECK(gui_alias.body == gui_root.body);
  }

  // 2. Pair and status
  {
    const auto r = switch2con::http_request("POST", base + "/api/v1/pair", "{}");
    CHECK(r.status_code == 200);
    const auto j = nlohmann::json::parse(r.body);
    CHECK(j["state"] == "connected");
    CHECK(j["inputReady"] == true);
    CHECK(session.last_allow_pairing());
  }

  // 3. Input + invalid leaseMs rejection
  {
    const auto bad = switch2con::http_request("POST", base + "/api/v1/input", R"({"buttons":{"A":true},"leaseMs":40})");
    CHECK(bad.status_code == 400);
    const auto bj = nlohmann::json::parse(bad.body);
    CHECK(bj["ok"] == false);
    CHECK(bj["error"]["code"] == "INVALID_LEASE_MS");

    const auto bad_source = switch2con::http_request("POST", base + "/api/v1/input", R"({"buttons":{"A":true},"source":null})");
    CHECK(bad_source.status_code == 400);
    CHECK(nlohmann::json::parse(bad_source.body)["error"]["code"] == "INVALID_ARGUMENT");

    const auto bad_btn = switch2con::http_request("POST", base + "/api/v1/input", R"({"buttons":{"UNKNOWN_BTN":false}})");
    CHECK(bad_btn.status_code == 400);
    CHECK(nlohmann::json::parse(bad_btn.body)["error"]["code"] == "INVALID_ARGUMENT");

    const auto bad_connect = switch2con::http_request("POST", base + "/api/v1/connect", R"({"timeoutMs":"bad"})");
    CHECK(bad_connect.status_code == 400);
    CHECK(nlohmann::json::parse(bad_connect.body)["error"]["code"] == "INVALID_ARGUMENT");

    const auto ok = switch2con::http_request("POST", base + "/api/v1/input",
        R"({"buttons":{"A":true,"ZR":true},"leftStick":{"x":50,"y":-25},"leaseMs":200,"source":"test"})");
    CHECK(ok.status_code == 200);
    const auto oj = nlohmann::json::parse(ok.body);
    CHECK(oj["ok"] == true);
    CHECK(oj["neutral"] == false);
    CHECK(session.last_input().has(S2C_BTN_A));
    CHECK(session.last_input().has(S2C_BTN_ZR));
    CHECK(session.last_input().lx == 50);
    CHECK(session.last_input().ry == 0);

    const auto sw2_extra = switch2con::http_request("POST", base + "/api/v1/input",
        R"({"buttons":{"C":true,"GL":true,"GR":true},"imu":{"quaternion":{"w":1.0,"x":0.0,"y":0.0,"z":0.0},"accel":{"x":0.0,"y":0.0,"z":1.0},"tick800":120,"elapsedTicks":4},"leaseMs":150,"source":"imu-test"})");
    CHECK(sw2_extra.status_code == 200);
    CHECK(session.last_input().has(S2C_BTN_C));
    CHECK(session.last_input().has(S2C_BTN_GL));
    CHECK(session.last_input().has(S2C_BTN_GR));
    CHECK(session.last_input().imu.enabled);
    CHECK(session.last_input().imu.tick800 == 120);
  }

  // 4. Neutralize
  {
    const auto r = switch2con::http_request("POST", base + "/api/v1/input/neutral", "{}");
    CHECK(r.status_code == 200);
    CHECK(switch2con::is_neutral(session.last_input()));
  }

  // 5. Disconnect -> wake
  {
    const auto d = switch2con::http_request("POST", base + "/api/v1/disconnect", "{}");
    CHECK(d.status_code == 200);
    CHECK(nlohmann::json::parse(d.body)["state"] == "paused");

    const auto w = switch2con::http_request("POST", base + "/api/v1/wake", R"({"waitForReady":true})");
    CHECK(w.status_code == 200);
    CHECK(nlohmann::json::parse(w.body)["state"] == "connected");
    CHECK(session.wake_count() == 1);

    const auto u = switch2con::http_request("POST", base + "/api/v1/unpair", "{}");
    CHECK(u.status_code == 200);
    const auto uj = nlohmann::json::parse(u.body);
    CHECK(uj["state"] == "paused");
    CHECK(uj["pairingLtkReady"] == false);
    CHECK(uj["peerAddress"].is_null());
    CHECK(session.unpair_count() == 1);

    const auto w2 = switch2con::http_request("POST", base + "/api/v1/wake", R"({"waitForReady":true})");
    CHECK(w2.status_code == 200);
  }

  // 6. WebSocket /ws/v1/input (JSON + binary + neutralOnClose)
  {
    switch2con::WsClient ws;
    std::string err;
    CHECK(ws.connect(switch2con::http_to_ws_url(base, "/ws/v1/input?neutralOnClose=true"), err));

    CHECK(ws.send_text(R"({"type":"input","seq":7,"ack":true,"buttons":{"X":true},"leaseMs":300})", err));
    std::string ack_msg;
    bool closed = false;
    CHECK(ws.receive_text(ack_msg, closed, err));
    CHECK(!closed);
    const auto ack = nlohmann::json::parse(ack_msg);
    CHECK(ack["type"] == "ack");
    CHECK(ack["ok"] == true);
    CHECK(ack["seq"] == 7);
    CHECK(session.last_input().has(S2C_BTN_X));

    // Binary 16-byte frame: Y button + ack
    std::uint8_t bin[16] = {};
    bin[0] = 0x01;
    bin[1] = 0x04;  // S2C_BTN_Y
    bin[15] = 0x01; // ack
    CHECK(ws.send_binary(bin, sizeof(bin), err));
    CHECK(ws.receive_text(ack_msg, closed, err));
    CHECK(nlohmann::json::parse(ack_msg)["ok"] == true);
    CHECK(session.last_input().has(S2C_BTN_Y));

    ws.close();
    std::this_thread::sleep_for(std::chrono::milliseconds(80));
    CHECK(switch2con::is_neutral(session.last_input()));
  }

  // 7. WebSocket /ws/v1/events (initial state + live rumble push)
  {
    switch2con::WsClient ev_ws;
    std::string err;
    CHECK(ev_ws.connect(switch2con::http_to_ws_url(base, "/ws/v1/events?topics=state,rumble"), err));

    std::string msg;
    bool closed = false;
    CHECK(ev_ws.receive_text(msg, closed, err));
    const auto state_ev = nlohmann::json::parse(msg);
    CHECK(state_ev["type"] == "state");
    CHECK(state_ev["state"] == "connected");

    session.inject_rumble(0.75, 0.25);
    CHECK(ev_ws.receive_text(msg, closed, err));
    const auto rumble_ev = nlohmann::json::parse(msg);
    CHECK(rumble_ev["type"] == "rumble");
    CHECK(rumble_ev["events"].size() == 1);
    CHECK(rumble_ev["events"][0]["leftMotor"] == 0.75);
    CHECK(rumble_ev["events"][0]["rightMotor"] == 0.25);

    ev_ws.close();
  }

  // 8. WsClient::cancel() unblocks a blocking receive_text promptly
  {
    switch2con::WsClient ev_ws;
    std::string err;
    CHECK(ev_ws.connect(switch2con::http_to_ws_url(base, "/ws/v1/events?topics=rumble"), err));
    std::thread canceller([&ev_ws]() {
      std::this_thread::sleep_for(std::chrono::milliseconds(80));
      ev_ws.cancel();
    });
    const auto t0 = std::chrono::steady_clock::now();
    std::string msg;
    bool closed = false;
    const bool ok = ev_ws.receive_text(msg, closed, err);
    const auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - t0).count();
    canceller.join();
    CHECK(!ok);
    CHECK(elapsed_ms < 2000);
    ev_ws.close();
  }

  server.stop();
  return 0;
}

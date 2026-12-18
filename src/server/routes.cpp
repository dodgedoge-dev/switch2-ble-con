#include "routes.h"

#include "controller_input.h"
#include "gui_assets.h"
#include "input_lease.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <string>
#include <thread>

#ifndef SWITCH2CON_VERSION
#define SWITCH2CON_VERSION "1.0.0"
#endif

namespace switch2con {
namespace {

crow::response make_html_response(std::string_view html) {
  crow::response resp(200, std::string(html));
  resp.set_header("Content-Type", "text/html; charset=utf-8");
  resp.set_header("Cache-Control", "no-store");
  return resp;
}

crow::response make_json_response(int status_code, const nlohmann::json& body) {
  crow::response resp(status_code, body.dump());
  resp.set_header("Content-Type", "application/json; charset=utf-8");
  return resp;
}

crow::response make_error_response(int status_code, const std::string& code, const std::string& message) {
  return make_json_response(status_code, nlohmann::json{
      {"ok", false},
      {"error", {
          {"code", code},
          {"message", message},
      }},
  });
}

crow::response map_session_error(int s2c_code, const std::string& message) {
  switch (s2c_code) {
    case S2C_ERR_INVALID_ARGUMENT:
      return make_error_response(400, "INVALID_ARGUMENT", message);
    case S2C_ERR_INVALID_LEASE:
      return make_error_response(400, "INVALID_LEASE_MS", message);
    case S2C_ERR_FIRMWARE_MISSING:
      return make_error_response(500, "FIRMWARE_MISSING", message);
    case S2C_ERR_NOT_STARTED:
      return make_error_response(409, "BTSTACK_NOT_STARTED", message);
    case S2C_ERR_ALREADY_CONNECTED:
      return make_error_response(409, "ALREADY_CONNECTED", message);
    case S2C_ERR_TIMEOUT:
      return make_error_response(504, "TIMEOUT", message);
    default:
      return make_error_response(500, "INTERNAL_ERROR", message.empty() ? "Runtime operation failed." : message);
  }
}

bool parse_optional_body(const crow::request& req, nlohmann::json& out, std::string& error) {
  if (req.body.empty()) {
    out = nlohmann::json::object();
    return true;
  }
  try {
    out = nlohmann::json::parse(req.body);
    if (!out.is_object()) {
      error = "Request body must be a JSON object.";
      return false;
    }
    return true;
  } catch (const std::exception& ex) {
    error = std::string("Invalid JSON body: ") + ex.what();
    return false;
  }
}

enum class WaitReadyResult {
  Ready,
  TimedOut,
  SessionInactive,
};

WaitReadyResult wait_until_input_ready(
    ISession& session,
    int timeout_ms,
    const std::function<bool()>& is_shutting_down) {
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(std::max(0, timeout_ms));
  while (std::chrono::steady_clock::now() < deadline) {
    if (session.is_input_ready()) {
      return WaitReadyResult::Ready;
    }
    if (is_shutting_down && is_shutting_down()) {
      return WaitReadyResult::SessionInactive;
    }
    const auto st = session.state_name();
    if (st == "error" || st == "stopped" || st == "paused") {
      return WaitReadyResult::SessionInactive;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  return session.is_input_ready() ? WaitReadyResult::Ready : WaitReadyResult::TimedOut;
}

crow::response make_wait_failure_response(ISession& session, WaitReadyResult wait_res, const std::string& timeout_msg) {
  if (wait_res == WaitReadyResult::TimedOut) {
    return make_error_response(504, "TIMEOUT", timeout_msg);
  }
  const auto st = session.status_json();
  const std::string state_name = st.value("state", "stopped");
  std::string msg = "Session entered state '" + state_name + "' before Switch 2 became ready.";
  if (st.contains("error") && st["error"].is_string() && !st["error"].get<std::string>().empty()) {
    msg = st["error"].get<std::string>();
  }
  const int http_status = (state_name == "error") ? 500 : 409;
  const std::string code = (state_name == "error") ? "INTERNAL_ERROR" : "NOT_CONNECTED";
  return make_error_response(http_status, code, msg);
}

}  // namespace

void register_rest_routes(
    crow::SimpleApp& app,
    ISession& session,
    std::function<void()> on_shutdown_requested,
    std::function<bool()> is_shutting_down) {

  CROW_ROUTE(app, "/").methods("GET"_method)([]() {
    return make_html_response(gui_index_html());
  });

  CROW_ROUTE(app, "/gui").methods("GET"_method)([]() {
    return make_html_response(gui_index_html());
  });

  CROW_ROUTE(app, "/api/v1/health").methods("GET"_method)([]() {
    return make_json_response(200, nlohmann::json{
        {"ok", true},
        {"service", "switch2con"},
        {"version", SWITCH2CON_VERSION},
        {"transport", "windows_btstack_winusb"},
        {"features", {
            "switch2_pro2_ble_v1",
            "switch2_extra_buttons_v1",
            "imu_motion30_v1",
            "wake_console_v1",
            "gamepad_input_lease_v1",
            "hd_rumble2_v1",
        }},
    });
  });

  CROW_ROUTE(app, "/api/v1/status").methods("GET"_method)([&session]() {
    return make_json_response(200, session.status_json());
  });

  auto handle_connect = [&session, is_shutting_down](const crow::request& req, bool force_pairing) {
    nlohmann::json body;
    std::string parse_err;
    if (!parse_optional_body(req, body, parse_err)) {
      return make_error_response(400, "INVALID_ARGUMENT", parse_err);
    }

    bool allow_pairing = false;
    bool wake_console = false;
    int wake_delay_ms = 10000;
    bool wait_for_ready = false;
    int timeout_ms = 30000;
    try {
      allow_pairing = force_pairing || body.value("allowPairing", false);
      wake_console = force_pairing ? false : body.value("wakeConsole", false);
      wake_delay_ms = std::clamp(body.value("wakeDelayMs", 10000), 0, 60000);
      wait_for_ready = body.value("waitForReady", false);
      timeout_ms = std::clamp(body.value("timeoutMs", 30000), 100, 300000);
    } catch (const std::exception& ex) {
      return make_error_response(400, "INVALID_ARGUMENT", ex.what());
    }

    std::string err;
    const int code = session.connect(allow_pairing, wake_console, wake_delay_ms, err);
    if (code != S2C_OK) {
      return map_session_error(code, err);
    }
    if (wait_for_ready) {
      const auto wait_res = wait_until_input_ready(session, timeout_ms, is_shutting_down);
      if (wait_res != WaitReadyResult::Ready) {
        return make_wait_failure_response(session, wait_res, "Timed out waiting for Switch 2 inputReady.");
      }
    }
    return make_json_response(200, session.status_json());
  };

  CROW_ROUTE(app, "/api/v1/connect").methods("POST"_method)([handle_connect](const crow::request& req) {
    return handle_connect(req, false);
  });

  CROW_ROUTE(app, "/api/v1/pair").methods("POST"_method)([handle_connect](const crow::request& req) {
    return handle_connect(req, true);
  });

  CROW_ROUTE(app, "/api/v1/wake").methods("POST"_method)([&session, is_shutting_down](const crow::request& req) {
    nlohmann::json body;
    std::string parse_err;
    if (!parse_optional_body(req, body, parse_err)) {
      return make_error_response(400, "INVALID_ARGUMENT", parse_err);
    }
    bool wait_for_ready = false;
    int timeout_ms = 15000;
    try {
      wait_for_ready = body.value("waitForReady", false);
      timeout_ms = std::clamp(body.value("timeoutMs", 15000), 100, 300000);
    } catch (const std::exception& ex) {
      return make_error_response(400, "INVALID_ARGUMENT", ex.what());
    }

    std::string err;
    int code = S2C_OK;
    if (!session.has_started()) {
      code = session.connect(false, true, 0, err);
    } else {
      code = session.wake(err);
    }
    if (code != S2C_OK) {
      return map_session_error(code, err);
    }
    if (wait_for_ready) {
      const auto wait_res = wait_until_input_ready(session, timeout_ms, is_shutting_down);
      if (wait_res != WaitReadyResult::Ready) {
        return make_wait_failure_response(session, wait_res, "Timed out waiting for Switch 2 wake & inputReady.");
      }
    }
    return make_json_response(200, session.status_json());
  });

  CROW_ROUTE(app, "/api/v1/disconnect").methods("POST"_method)([&session]() {
    if (!session.has_started()) {
      return make_json_response(200, nlohmann::json{{"ok", true}, {"state", session.state_name()}});
    }
    std::string err;
    const int code = session.pause(err);
    if (code != S2C_OK) {
      return map_session_error(code, err);
    }
    return make_json_response(200, nlohmann::json{{"ok", true}, {"state", session.state_name()}});
  });

  CROW_ROUTE(app, "/api/v1/unpair").methods("POST"_method)([&session]() {
    std::string err;
    const int code = session.unpair(err);
    if (code != S2C_OK) {
      return map_session_error(code, err);
    }
    return make_json_response(200, session.status_json());
  });

  CROW_ROUTE(app, "/api/v1/input").methods("POST"_method)([&session](const crow::request& req) {
    nlohmann::json body;
    std::string parse_err;
    if (!parse_optional_body(req, body, parse_err)) {
      return make_error_response(400, "INVALID_ARGUMENT", parse_err);
    }

    std::optional<int> lease_ms;
    try {
      lease_ms = parse_optional_lease_ms(body);
    } catch (const std::exception& ex) {
      return make_error_response(400, "INVALID_LEASE_MS", ex.what());
    }

    ControllerInput input;
    std::string source = "api";
    try {
      input = controller_input_from_json(body);
      source = body.value("source", std::string("api"));
    } catch (const std::exception& ex) {
      return make_error_response(400, "INVALID_ARGUMENT", ex.what());
    }

    std::string err;
    const int code = session.submit_input(input, lease_ms, source, err);
    if (code != S2C_OK) {
      return map_session_error(code, err);
    }
    const auto state = session.input_json();
    return make_json_response(200, nlohmann::json{
        {"ok", true},
        {"sequence", state.value("sequence", 0)},
        {"neutral", is_neutral(input)},
        {"leaseMs", lease_ms.has_value() ? nlohmann::json(*lease_ms) : nlohmann::json(nullptr)},
    });
  });

  CROW_ROUTE(app, "/api/v1/input/neutral").methods("POST"_method)([&session]() {
    std::string err;
    const int code = session.neutralize(err);
    if (code != S2C_OK) {
      return map_session_error(code, err);
    }
    const auto state = session.input_json();
    return make_json_response(200, nlohmann::json{
        {"ok", true},
        {"sequence", state.value("sequence", 0)},
        {"neutral", true},
    });
  });

  CROW_ROUTE(app, "/api/v1/input").methods("GET"_method)([&session]() {
    return make_json_response(200, session.input_json());
  });

  CROW_ROUTE(app, "/api/v1/rumble").methods("GET"_method)([&session]() {
    return make_json_response(200, session.rumble_json());
  });

  CROW_ROUTE(app, "/api/v1/diagnostics").methods("GET"_method)([&session]() {
    return make_json_response(200, session.diagnostics_json());
  });

  CROW_ROUTE(app, "/api/v1/shutdown").methods("POST"_method)([on_shutdown_requested]() {
    if (on_shutdown_requested) {
      std::thread([cb = on_shutdown_requested]() {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        cb();
      }).detach();
    }
    return make_json_response(200, nlohmann::json{{"ok", true}, {"shuttingDown", true}});
  });
}

}  // namespace switch2con

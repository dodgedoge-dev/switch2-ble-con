#include "commands.h"

#include "controller_input.h"
#include "http_ws_client.h"
#include "input_lease.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shellapi.h>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <iomanip>
#include <iostream>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace switch2con {
namespace {

std::atomic<bool> g_watch_stop{false};
std::mutex g_watch_ws_mutex;
WsClient* g_watch_ws = nullptr;

BOOL WINAPI watch_ctrl_handler(DWORD ctrl_type) {
  if (ctrl_type == CTRL_C_EVENT || ctrl_type == CTRL_BREAK_EVENT || ctrl_type == CTRL_CLOSE_EVENT) {
    g_watch_stop.store(true);
    std::lock_guard<std::mutex> lock(g_watch_ws_mutex);
    if (g_watch_ws) {
      g_watch_ws->cancel();
    }
    return TRUE;
  }
  return FALSE;
}

struct WatchCtrlGuard {
  explicit WatchCtrlGuard(WsClient* ws) {
    g_watch_stop.store(false);
    {
      std::lock_guard<std::mutex> lock(g_watch_ws_mutex);
      g_watch_ws = ws;
    }
    SetConsoleCtrlHandler(watch_ctrl_handler, TRUE);
  }
  ~WatchCtrlGuard() {
    SetConsoleCtrlHandler(watch_ctrl_handler, FALSE);
    std::lock_guard<std::mutex> lock(g_watch_ws_mutex);
    g_watch_ws = nullptr;
  }
};

std::string join_url(const std::string& base, const std::string& path) {
  std::string out = base;
  while (!out.empty() && out.back() == '/') out.pop_back();
  return out + path;
}

int print_response(const HttpResponse& resp, bool json_output, const std::string& label = {}) {
  if (!resp.transport_error.empty()) {
    if (json_output) {
      std::cout << nlohmann::json{
          {"ok", false},
          {"error", {{"code", "TRANSPORT_ERROR"}, {"message", resp.transport_error}}},
      }.dump(2) << '\n';
    } else {
      std::cerr << "Error: " << resp.transport_error << '\n';
    }
    return 1;
  }

  nlohmann::json parsed;
  bool is_json = false;
  try {
    parsed = nlohmann::json::parse(resp.body);
    is_json = true;
  } catch (...) {
  }

  if (json_output) {
    std::cout << (is_json ? parsed.dump(2) : resp.body) << '\n';
    return (resp.status_code >= 200 && resp.status_code < 300) ? 0 : 1;
  }

  if (resp.status_code < 200 || resp.status_code >= 300) {
    if (is_json && parsed.contains("error") && parsed["error"].is_object()) {
      const auto& err_obj = parsed["error"];
      std::cerr << "Error (" << resp.status_code << "): ["
                << err_obj.value("code", std::string("ERROR")) << "] "
                << err_obj.value("message", resp.body) << '\n';
    } else {
      std::cerr << "Error (" << resp.status_code << "): " << resp.body << '\n';
    }
    return 1;
  }

  if (!is_json) {
    std::cout << resp.body << '\n';
    return 0;
  }

  if (!label.empty()) {
    std::cout << label << ": ";
  }
  if (parsed.contains("state")) {
    std::cout << "state=" << parsed.value("state", std::string("unknown"));
    if (parsed.contains("inputReady") && parsed["inputReady"].is_boolean()) {
      std::cout << " inputReady=" << (parsed["inputReady"].get<bool>() ? "true" : "false");
    }
    if (parsed.contains("pairingLtkReady") && parsed["pairingLtkReady"].is_boolean()) {
      std::cout << " pairingLtkReady=" << (parsed["pairingLtkReady"].get<bool>() ? "true" : "false");
    }
    if (parsed.contains("peerAddress") && parsed["peerAddress"].is_string()) {
      std::cout << " peer=" << parsed["peerAddress"].get<std::string>();
    }
    if (parsed.contains("connectionTiming") && parsed["connectionTiming"].is_object()) {
      const auto& ct = parsed["connectionTiming"];
      if (ct.contains("actualIntervalMs") && ct["actualIntervalMs"].is_number()) {
        std::cout << " interval=" << ct["actualIntervalMs"].get<double>() << "ms";
      }
    }
    if (parsed.contains("inputLease") && parsed["inputLease"].is_object()) {
      const auto& lease = parsed["inputLease"];
      const bool active = lease.value("active", false);
      if (active) {
        std::cout << " lease=" << lease.value("remainingMs", 0) << "/" << lease.value("durationMs", 0) << "ms";
      } else {
        std::cout << " lease=idle(exp=" << lease.value("expirationCount", 0ULL) << ")";
      }
    }
    if (parsed.contains("rumble") && parsed["rumble"].is_object()) {
      const auto& r = parsed["rumble"];
      std::cout << " rumble=L:" << std::fixed << std::setprecision(2) << r.value("leftMotor", 0.0)
                << "/R:" << r.value("rightMotor", 0.0);
    }
    std::cout << '\n';
  } else {
    std::cout << parsed.dump(2) << '\n';
  }
  return 0;
}

bool reject_extra_args(const std::string& subcommand, const std::vector<std::string>& args) {
  if (!args.empty()) {
    std::cerr << "Unknown option or unexpected argument for " << subcommand << ": " << args.front() << '\n';
    return false;
  }
  return true;
}

int emit_watch_error(bool json_output, const std::string& code, const std::string& message) {
  if (json_output) {
    std::cout << nlohmann::json{
        {"ok", false},
        {"error", {{"code", code}, {"message", message}}},
    }.dump(2) << '\n';
  } else {
    std::cerr << "Error: " << message << '\n';
  }
  return 1;
}

bool parse_int_arg(const std::string& text, int& out) {
  try {
    std::size_t idx = 0;
    const int val = std::stoi(text, &idx, 10);
    if (idx != text.size()) return false;
    out = val;
    return true;
  } catch (...) {
    return false;
  }
}

std::string motor_bar(double value) {
  const int filled = std::clamp(static_cast<int>(value * 20.0 + 0.5), 0, 20);
  std::string bar = "[";
  for (int i = 0; i < 20; ++i) bar.push_back(i < filled ? '#' : ' ');
  bar.push_back(']');
  return bar;
}

}  // namespace

int run_cli_command(
    const std::string& subcommand,
    const std::vector<std::string>& args,
    const CliOptions& opts) {
  const int safe_timeout_sec = std::clamp(opts.timeout_sec, 1, 86400);
  const int timeout_ms = safe_timeout_sec * 1000;

  if (subcommand == "status") {
    if (!reject_extra_args(subcommand, args)) return 2;
    return print_response(http_request("GET", join_url(opts.server_url, "/api/v1/status"), {}, timeout_ms), opts.json_output);
  }
  if (subcommand == "diagnostics") {
    if (!reject_extra_args(subcommand, args)) return 2;
    return print_response(http_request("GET", join_url(opts.server_url, "/api/v1/diagnostics"), {}, timeout_ms), opts.json_output);
  }
  if (subcommand == "disconnect") {
    if (!reject_extra_args(subcommand, args)) return 2;
    return print_response(http_request("POST", join_url(opts.server_url, "/api/v1/disconnect"), "{}", timeout_ms), opts.json_output);
  }
  if (subcommand == "unpair") {
    if (!reject_extra_args(subcommand, args)) return 2;
    return print_response(http_request("POST", join_url(opts.server_url, "/api/v1/unpair"), "{}", timeout_ms), opts.json_output, "unpair");
  }
  if (subcommand == "neutral") {
    if (!reject_extra_args(subcommand, args)) return 2;
    return print_response(http_request("POST", join_url(opts.server_url, "/api/v1/input/neutral"), "{}", timeout_ms), opts.json_output);
  }
  if (subcommand == "shutdown") {
    if (!reject_extra_args(subcommand, args)) return 2;
    return print_response(http_request("POST", join_url(opts.server_url, "/api/v1/shutdown"), "{}", timeout_ms), opts.json_output);
  }
  if (subcommand == "gui") {
    if (!reject_extra_args(subcommand, args)) return 2;
    const std::string gui_url = join_url(opts.server_url, "/");
    const auto rc = reinterpret_cast<INT_PTR>(
        ShellExecuteA(nullptr, "open", gui_url.c_str(), nullptr, nullptr, SW_SHOWNORMAL));
    if (rc <= 32) {
      std::cerr << "Failed to open browser for " << gui_url << " (ShellExecute code " << rc << ")\n";
      return 1;
    }
    if (opts.json_output) {
      std::cout << nlohmann::json{{"ok", true}, {"url", gui_url}}.dump(2) << '\n';
    } else {
      std::cout << "Opened GUI: " << gui_url << '\n';
    }
    return 0;
  }

  if (subcommand == "pair") {
    bool wait = false;
    for (const auto& a : args) {
      if (a == "--wait") wait = true;
      else {
        std::cerr << "Unknown option for pair: " << a << '\n';
        return 2;
      }
    }
    const nlohmann::json body{{"waitForReady", wait}, {"timeoutMs", timeout_ms}};
    const int http_timeout = wait ? timeout_ms + 5000 : timeout_ms;
    return print_response(http_request("POST", join_url(opts.server_url, "/api/v1/pair"), body.dump(), http_timeout), opts.json_output, "pair");
  }

  if (subcommand == "connect") {
    bool wake = false;
    bool wait = false;
    int wake_delay_ms = 10000;
    for (std::size_t i = 0; i < args.size(); ++i) {
      if (args[i] == "--wake") {
        wake = true;
      } else if (args[i] == "--wait") {
        wait = true;
      } else if (args[i] == "--wake-delay-ms") {
        if (i + 1 >= args.size()) {
          std::cerr << "Option --wake-delay-ms requires a value.\n";
          return 2;
        }
        if (!parse_int_arg(args[++i], wake_delay_ms) || wake_delay_ms < 0 || wake_delay_ms > 60000) {
          std::cerr << "Invalid --wake-delay-ms value (must be 0..60000).\n";
          return 2;
        }
      } else {
        std::cerr << "Unknown option for connect: " << args[i] << '\n';
        return 2;
      }
    }
    const nlohmann::json body{
        {"allowPairing", false},
        {"wakeConsole", wake},
        {"wakeDelayMs", wake_delay_ms},
        {"waitForReady", wait},
        {"timeoutMs", timeout_ms},
    };
    const int http_timeout = wait ? timeout_ms + 5000 : timeout_ms;
    return print_response(http_request("POST", join_url(opts.server_url, "/api/v1/connect"), body.dump(), http_timeout), opts.json_output, "connect");
  }

  if (subcommand == "wake") {
    bool wait = false;
    for (const auto& a : args) {
      if (a == "--wait") wait = true;
      else {
        std::cerr << "Unknown option for wake: " << a << '\n';
        return 2;
      }
    }
    const nlohmann::json body{{"waitForReady", wait}, {"timeoutMs", timeout_ms}};
    const int http_timeout = wait ? timeout_ms + 5000 : timeout_ms;
    return print_response(http_request("POST", join_url(opts.server_url, "/api/v1/wake"), body.dump(), http_timeout), opts.json_output, "wake");
  }

  if (subcommand == "press") {
    int duration_ms = 100;
    std::optional<int> lease_ms;
    std::vector<std::string> btn_names;
    for (std::size_t i = 0; i < args.size(); ++i) {
      if (args[i] == "--ms") {
        if (i + 1 >= args.size()) {
          std::cerr << "Option --ms requires a value.\n";
          return 2;
        }
        if (!parse_int_arg(args[++i], duration_ms) || duration_ms < 0) {
          std::cerr << "Invalid --ms value.\n";
          return 2;
        }
      } else if (args[i] == "--lease-ms") {
        if (i + 1 >= args.size()) {
          std::cerr << "Option --lease-ms requires a value.\n";
          return 2;
        }
        int val = 0;
        if (!parse_int_arg(args[++i], val) || !is_valid_lease_ms(val)) {
          std::cerr << "Invalid --lease-ms value (must be 50..600).\n";
          return 2;
        }
        lease_ms = val;
      } else if (!args[i].empty() && args[i][0] == '-') {
        std::cerr << "Unknown option for press: " << args[i] << '\n';
        return 2;
      } else {
        btn_names.push_back(args[i]);
      }
    }
    if (btn_names.empty()) {
      std::cerr << "Usage: switch2con press <buttons...> [--ms 100] [--lease-ms <50..600>]\n";
      return 2;
    }

    ControllerInput input;
    for (const auto& name : btn_names) {
      const auto mask = parse_button_name(name);
      if (!mask.has_value()) {
        std::cerr << "Unknown button: " << name << '\n';
        return 2;
      }
      input.set(*mask, true);
    }

    auto body = controller_input_to_json(input);
    body["source"] = "cli";
    if (lease_ms.has_value()) {
      body["leaseMs"] = *lease_ms;
    } else if (duration_ms >= 50 && duration_ms <= 500) {
      body["leaseMs"] = std::min(600, duration_ms + 100);
    }

    const auto press_resp = http_request("POST", join_url(opts.server_url, "/api/v1/input"), body.dump(), timeout_ms);
    if (!press_resp.transport_error.empty() || press_resp.status_code < 200 || press_resp.status_code >= 300) {
      return print_response(press_resp, opts.json_output);
    }
    if (duration_ms > 0) {
      std::this_thread::sleep_for(std::chrono::milliseconds(duration_ms));
    }
    const auto neutral_resp = http_request("POST", join_url(opts.server_url, "/api/v1/input/neutral"), "{}", timeout_ms);
    return print_response(neutral_resp, opts.json_output);
  }

  if (subcommand == "stick") {
    if (args.size() < 3) {
      std::cerr << "Usage: switch2con stick <left|right> <x> <y> [--ms 300] [--lease-ms <50..600>]\n";
      return 2;
    }
    const std::string side = args[0];
    if (side != "left" && side != "right") {
      std::cerr << "Stick side must be 'left' or 'right'.\n";
      return 2;
    }
    int x = 0;
    int y = 0;
    if (!parse_int_arg(args[1], x) || !parse_int_arg(args[2], y) || x < -100 || x > 100 || y < -100 || y > 100) {
      std::cerr << "Stick coordinates x, y must be integers in [-100, 100].\n";
      return 2;
    }
    int duration_ms = 300;
    std::optional<int> lease_ms;
    for (std::size_t i = 3; i < args.size(); ++i) {
      if (args[i] == "--ms") {
        if (i + 1 >= args.size()) {
          std::cerr << "Option --ms requires a value.\n";
          return 2;
        }
        if (!parse_int_arg(args[++i], duration_ms) || duration_ms < 0) {
          std::cerr << "Invalid --ms value.\n";
          return 2;
        }
      } else if (args[i] == "--lease-ms") {
        if (i + 1 >= args.size()) {
          std::cerr << "Option --lease-ms requires a value.\n";
          return 2;
        }
        int val = 0;
        if (!parse_int_arg(args[++i], val) || !is_valid_lease_ms(val)) {
          std::cerr << "Invalid --lease-ms value (must be 50..600).\n";
          return 2;
        }
        lease_ms = val;
      } else {
        std::cerr << "Unknown option for stick: " << args[i] << '\n';
        return 2;
      }
    }

    ControllerInput input;
    if (side == "left") {
      input.lx = static_cast<std::int16_t>(x);
      input.ly = static_cast<std::int16_t>(y);
    } else {
      input.rx = static_cast<std::int16_t>(x);
      input.ry = static_cast<std::int16_t>(y);
    }
    auto body = controller_input_to_json(input);
    body["source"] = "cli";
    if (lease_ms.has_value()) {
      body["leaseMs"] = *lease_ms;
    } else if (duration_ms >= 50 && duration_ms <= 500) {
      body["leaseMs"] = std::min(600, duration_ms + 100);
    }

    const auto stick_resp = http_request("POST", join_url(opts.server_url, "/api/v1/input"), body.dump(), timeout_ms);
    if (!stick_resp.transport_error.empty() || stick_resp.status_code < 200 || stick_resp.status_code >= 300) {
      return print_response(stick_resp, opts.json_output);
    }
    if (duration_ms > 0) {
      std::this_thread::sleep_for(std::chrono::milliseconds(duration_ms));
    }
    const auto neutral_resp = http_request("POST", join_url(opts.server_url, "/api/v1/input/neutral"), "{}", timeout_ms);
    return print_response(neutral_resp, opts.json_output);
  }

  if (subcommand == "rumble") {
    bool watch = false;
    for (const auto& a : args) {
      if (a == "--watch") watch = true;
      else {
        std::cerr << "Unknown option for rumble: " << a << '\n';
        return 2;
      }
    }
    if (!watch) {
      return print_response(http_request("GET", join_url(opts.server_url, "/api/v1/rumble"), {}, timeout_ms), opts.json_output);
    }

    WsClient ws;
    std::string err;
    const std::string ws_url = http_to_ws_url(opts.server_url, "/ws/v1/events?topics=rumble");
    if (!ws.connect(ws_url, err, timeout_ms)) {
      return emit_watch_error(opts.json_output, "TRANSPORT_ERROR", err);
    }

    WatchCtrlGuard ctrl_guard(&ws);
    if (!opts.json_output) {
      std::cout << "Watching HD Rumble 2 events on " << ws_url << " (Ctrl+C to exit)...\n";
    }
    while (!g_watch_stop.load()) {
      std::string msg;
      bool closed = false;
      if (!ws.receive_text(msg, closed, err)) {
        if (!g_watch_stop.load()) {
          return emit_watch_error(opts.json_output, "WEBSOCKET_ERROR", err);
        }
        break;
      }
      if (closed) break;
      if (opts.json_output) {
        std::cout << msg << std::endl;
      } else {
        try {
          const auto j = nlohmann::json::parse(msg);
          if (j.value("type", "") == "rumble" && j.contains("events")) {
            for (const auto& ev : j["events"]) {
              const double l = ev.value("leftMotor", 0.0);
              const double r = ev.value("rightMotor", 0.0);
              std::cout << "#" << ev.value("sequence", 0ULL)
                        << " L:" << motor_bar(l) << " " << std::fixed << std::setprecision(2) << l
                        << " R:" << motor_bar(r) << " " << r << '\n';
            }
          }
        } catch (...) {
          std::cout << msg << '\n';
        }
      }
    }
    ws.close();
    return 0;
  }

  std::cerr << "Unknown command: " << subcommand << '\n';
  return 2;
}

}  // namespace switch2con

#include "ws_hub.h"

#include "controller_input.h"
#include "input_lease.h"

#include <algorithm>
#include <cctype>
#include <sstream>
#include <vector>

namespace switch2con {
namespace {

bool parse_bool_query(const char* val, bool fallback) {
  if (!val) return fallback;
  std::string s(val);
  std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  if (s == "0" || s == "false" || s == "no") return false;
  if (s == "1" || s == "true" || s == "yes") return true;
  return fallback;
}

EventSubscription parse_topics_query(const char* val) {
  EventSubscription sub;
  if (!val || *val == '\0') {
    return sub;
  }
  sub.state = false;
  sub.rumble = false;
  std::stringstream ss(val);
  std::string token;
  while (std::getline(ss, token, ',')) {
    std::transform(token.begin(), token.end(), token.begin(), [](unsigned char c) {
      return static_cast<char>(std::tolower(c));
    });
    if (token == "state") sub.state = true;
    else if (token == "rumble") sub.rumble = true;
  }
  return sub;
}

}  // namespace

WsHub::WsHub(ISession& session) : session_(session) {}

void WsHub::register_routes(crow::SimpleApp& app) {
  CROW_WEBSOCKET_ROUTE(app, "/ws/v1/input")
      .onaccept([](const crow::request& req, void** userdata) {
        auto* ctx = new InputWsContext();
        ctx->neutral_on_close = parse_bool_query(req.url_params.get("neutralOnClose"), true);
        if (const char* src = req.url_params.get("source"); src && *src != '\0') {
          ctx->default_source = src;
        }
        *userdata = ctx;
        return true;
      })
      .onopen([this](crow::websocket::connection& conn) {
        auto* ctx = static_cast<InputWsContext*>(conn.userdata());
        InputWsContext copy = ctx ? *ctx : InputWsContext{};
        if (ctx) {
          delete ctx;
          conn.userdata(nullptr);
        }
        std::lock_guard<std::mutex> lock(input_mutex_);
        input_clients_[&conn] = std::move(copy);
      })
      .onmessage([this](crow::websocket::connection& conn, const std::string& data, bool is_binary) {
        handle_input_message(conn, data, is_binary);
      })
      .onclose([this](crow::websocket::connection& conn, const std::string&, std::uint16_t) {
        bool neutralize_on_close = true;
        {
          std::lock_guard<std::mutex> lock(input_mutex_);
          if (auto it = input_clients_.find(&conn); it != input_clients_.end()) {
            neutralize_on_close = it->second.neutral_on_close;
            input_clients_.erase(it);
          }
        }
        if (auto* ctx = static_cast<InputWsContext*>(conn.userdata())) {
          neutralize_on_close = ctx->neutral_on_close;
          delete ctx;
          conn.userdata(nullptr);
        }
        if (neutralize_on_close && session_.has_started()) {
          std::string err;
          (void)session_.neutralize(err);
        }
      });

  CROW_WEBSOCKET_ROUTE(app, "/ws/v1/events")
      .onaccept([](const crow::request& req, void** userdata) {
        auto* sub = new EventSubscription(parse_topics_query(req.url_params.get("topics")));
        *userdata = sub;
        return true;
      })
      .onopen([this](crow::websocket::connection& conn) {
        auto* sub = static_cast<EventSubscription*>(conn.userdata());
        EventSubscription copy = sub ? *sub : EventSubscription{};
        if (sub) {
          delete sub;
          conn.userdata(nullptr);
        }
        {
          std::lock_guard<std::mutex> lock(events_mutex_);
          event_clients_[&conn] = copy;
        }
        if (copy.state) {
          const auto st = session_.status_json();
          nlohmann::json snapshot{
              {"type", "state"},
              {"state", st.value("state", "stopped")},
              {"inputReady", st.value("inputReady", false)},
              {"peerAddress", st.contains("peerAddress") ? st["peerAddress"] : nlohmann::json(nullptr)},
              {"actualIntervalMs", st.contains("connectionTiming") && st["connectionTiming"].contains("actualIntervalMs")
                  ? st["connectionTiming"]["actualIntervalMs"]
                  : nlohmann::json(nullptr)},
          };
          conn.send_text(snapshot.dump());
        }
      })
      .onclose([this](crow::websocket::connection& conn, const std::string&, std::uint16_t) {
        {
          std::lock_guard<std::mutex> lock(events_mutex_);
          event_clients_.erase(&conn);
        }
        if (auto* sub = static_cast<EventSubscription*>(conn.userdata())) {
          delete sub;
          conn.userdata(nullptr);
        }
      });
}

void WsHub::handle_input_message(crow::websocket::connection& conn, const std::string& data, bool is_binary) {
  std::string default_source = "ws";
  {
    std::lock_guard<std::mutex> lock(input_mutex_);
    if (auto it = input_clients_.find(&conn); it != input_clients_.end()) {
      default_source = it->second.default_source;
    }
  }

  bool ack = false;
  nlohmann::json seq_val = nullptr;
  std::string error;
  int code = S2C_OK;

  if (is_binary) {
    BinaryInputFrame frame;
    if (!decode_binary_input_frame(
            reinterpret_cast<const std::uint8_t*>(data.data()), data.size(), frame, error)) {
      conn.send_text(nlohmann::json{
          {"type", "ack"},
          {"ok", false},
          {"error", error},
      }.dump());
      return;
    }
    ack = frame.request_ack;
    code = session_.submit_input(frame.input, frame.lease_ms, default_source, error);
  } else {
    try {
      const auto payload = nlohmann::json::parse(data);
      if (!payload.is_object()) {
        throw std::invalid_argument("WebSocket message must be a JSON object.");
      }
      ack = payload.value("ack", false);
      if (payload.contains("seq")) {
        seq_val = payload["seq"];
      }
      const auto type = payload.value("type", std::string("input"));
      if (type != "input") {
        throw std::invalid_argument("Unsupported WebSocket input message type: " + type);
      }
      const auto input = controller_input_from_json(payload);
      const auto lease_ms = parse_optional_lease_ms(payload);
      const auto source = payload.value("source", default_source);
      code = session_.submit_input(input, lease_ms, source, error);
    } catch (const std::exception& ex) {
      conn.send_text(nlohmann::json{
          {"type", "ack"},
          {"ok", false},
          {"seq", seq_val},
          {"error", ex.what()},
      }.dump());
      return;
    }
  }

  if (ack || code != S2C_OK) {
    nlohmann::json resp{
        {"type", "ack"},
        {"ok", code == S2C_OK},
        {"seq", seq_val},
    };
    if (code == S2C_OK) {
      auto r = session_.rumble_json();
      r.erase("ok");
      resp["rumble"] = std::move(r);
    } else {
      resp["error"] = error;
    }
    conn.send_text(resp.dump());
  }
}

void WsHub::broadcast_state(const nlohmann::json& state_event) {
  const std::string text = state_event.dump();
  std::lock_guard<std::mutex> lock(events_mutex_);
  for (const auto& [conn, sub] : event_clients_) {
    if (sub.state) {
      conn->send_text(text);
    }
  }
}

void WsHub::broadcast_rumble_batch(
    std::uint64_t epoch,
    std::uint64_t overflow_count,
    const RumbleEvent* events,
    int count) {
  if (!events || count <= 0) return;
  nlohmann::json arr = nlohmann::json::array();
  for (int i = 0; i < count; ++i) {
    arr.push_back({
        {"sequence", events[i].sequence},
        {"timestampUs", events[i].timestamp_us},
        {"leftMotor", events[i].left_motor},
        {"rightMotor", events[i].right_motor},
    });
  }
  const std::string text = nlohmann::json{
      {"type", "rumble"},
      {"epoch", epoch},
      {"overflowCount", overflow_count},
      {"events", std::move(arr)},
  }.dump();

  std::lock_guard<std::mutex> lock(events_mutex_);
  for (const auto& [conn, sub] : event_clients_) {
    if (sub.rumble) {
      conn->send_text(text);
    }
  }
}

void WsHub::close_all() {
  {
    std::lock_guard<std::mutex> lock(input_mutex_);
    for (const auto& [conn, _] : input_clients_) {
      conn->close("server shutdown");
    }
  }
  {
    std::lock_guard<std::mutex> lock(events_mutex_);
    for (const auto& [conn, _] : event_clients_) {
      conn->close("server shutdown");
    }
  }
}

}  // namespace switch2con

#pragma once

#include "session_interface.h"

#include <crow.h>
#include <nlohmann/json.hpp>

#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_map>

namespace switch2con {

struct InputWsContext {
  bool neutral_on_close = true;
  std::string default_source = "ws";
};

struct EventSubscription {
  bool state = true;
  bool rumble = true;
};

/**
 * @brief Thread-safe manager for /ws/v1/input and /ws/v1/events WebSocket connections.
 */
class WsHub {
 public:
  explicit WsHub(ISession& session);

  void register_routes(crow::SimpleApp& app);

  void broadcast_state(const nlohmann::json& state_event);
  void broadcast_rumble_batch(
      std::uint64_t epoch,
      std::uint64_t overflow_count,
      const RumbleEvent* events,
      int count);

  void close_all();

 private:
  void handle_input_message(crow::websocket::connection& conn, const std::string& data, bool is_binary);

  ISession& session_;
  std::mutex events_mutex_;
  std::unordered_map<crow::websocket::connection*, EventSubscription> event_clients_;
  std::mutex input_mutex_;
  std::unordered_map<crow::websocket::connection*, InputWsContext> input_clients_;
};

}  // namespace switch2con

#pragma once

#include "controller_input.h"
#include "switch2con.h"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <functional>
#include <optional>
#include <string>

namespace switch2con {

struct SessionOptions {
  std::string firmware_dir;
  std::string tlv_dir;
  std::string log_path;
  bool allow_pairing = false;
  bool wake_console = false;
  int wake_delay_ms = 10000;
};

struct RumbleEvent {
  std::uint64_t sequence = 0;
  std::uint64_t epoch = 0;
  std::int64_t timestamp_us = 0;
  double left_motor = 0.0;
  double right_motor = 0.0;
};

/**
 * @brief Abstract session interface separating the HTTP/WebSocket server from the BTstack WinUSB runtime.
 */
class ISession {
 public:
  using StateCallback = std::function<void(const nlohmann::json&)>;

  virtual ~ISession() = default;

  virtual int start(std::string& error) = 0;
  virtual int connect(bool allow_pairing, bool wake_console, int wake_delay_ms, std::string& error) = 0;
  virtual int pause(std::string& error) = 0;
  virtual int resume(bool allow_pairing, bool wake_console, int wake_delay_ms, std::string& error) = 0;
  virtual int wake(std::string& error) = 0;
  virtual int unpair(std::string& error) = 0;
  virtual void stop() = 0;

  virtual bool has_started() const = 0;
  virtual bool is_input_ready() const = 0;
  virtual std::string state_name() const = 0;

  virtual int submit_input(
      const ControllerInput& input,
      std::optional<int> lease_ms,
      const std::string& source,
      std::string& error) = 0;
  virtual int neutralize(std::string& error) = 0;

  virtual nlohmann::json status_json() const = 0;
  virtual nlohmann::json input_json() const = 0;
  virtual nlohmann::json rumble_json() const = 0;
  virtual nlohmann::json diagnostics_json() const = 0;

  virtual int wait_rumble_events(
      RumbleEvent* out_events,
      int capacity,
      int timeout_ms,
      std::uint64_t* out_overflow_count = nullptr) = 0;

  virtual void set_state_callback(StateCallback callback) = 0;
};

}  // namespace switch2con

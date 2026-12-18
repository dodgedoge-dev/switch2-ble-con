#pragma once

#include "session_interface.h"

#include <memory>
#include <string>

namespace switch2con {

/**
 * @brief Windows BTstack + WinUSB runtime emulating a pure Nintendo Switch 2 Pro Controller.
 */
class BtstackNs2Runtime final : public ISession {
 public:
  explicit BtstackNs2Runtime(SessionOptions options);
  ~BtstackNs2Runtime() override;

  BtstackNs2Runtime(const BtstackNs2Runtime&) = delete;
  BtstackNs2Runtime& operator=(const BtstackNs2Runtime&) = delete;

  int start(std::string& error) override;
  int connect(bool allow_pairing, bool wake_console, int wake_delay_ms, std::string& error) override;
  int pause(std::string& error) override;
  int resume(bool allow_pairing, bool wake_console, int wake_delay_ms, std::string& error) override;
  int wake(std::string& error) override;
  int unpair(std::string& error) override;
  void stop() override;

  bool has_started() const override;
  bool is_input_ready() const override;
  std::string state_name() const override;

  int submit_input(
      const ControllerInput& input,
      std::optional<int> lease_ms,
      const std::string& source,
      std::string& error) override;
  int neutralize(std::string& error) override;

  nlohmann::json status_json() const override;
  nlohmann::json input_json() const override;
  nlohmann::json rumble_json() const override;
  nlohmann::json diagnostics_json() const override;

  int wait_rumble_events(
      RumbleEvent* out_events,
      int capacity,
      int timeout_ms,
      std::uint64_t* out_overflow_count = nullptr) override;

  void set_state_callback(StateCallback callback) override;

  std::string last_error() const;
  static bool is_available() noexcept;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace switch2con
